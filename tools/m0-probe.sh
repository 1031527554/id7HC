#!/bin/sh
# m0-probe.sh — BMW MGU (iDrive 7 / iDrive 8) 平台能力**只读**探测（v2）
#
# 目的：为「HiCar 车机端移植」的 M0 决策门收集证据。回答的问题是：
#   蓝牙栈能不能被第三方用？USB dongle（BT/Wi-Fi）的驱动在不在？
#   音频注入走 PulseAudio/ALSA/私有？H.264 硬解接口在哪？加密库有没有、版本够不够？
#   Wi-Fi 能否自建 AP/P2P（与无线 CarPlay 是否互斥）？USB 口被谁占着？/dev/net/tun 有没有？
#   渲染器与触摸通路现状？运行时（Node/JVM/Python）与工具链约束？
#
# 安全声明（本脚本遵守）：
#   · 只读：不创建/修改/删除车机上任何文件，不启停任何服务，不改网络，不动 carplay/aapd/oapcontroller。
#   · 不含任何有状态命令：不做 Wi-Fi 扫描、不做 p2p_find、不 modprobe（只做 modprobe -n 干跑）、不重启服务。
#   · 唯一可能的写动作是调用者自己把 stdout 重定向到文件；脚本本身不写。
#
# 用法（在车机 shell 内）：
#   sh /tmp/m0-probe.sh                      # 输出到 stdout
#   sh /tmp/m0-probe.sh > /tmp/m0.out 2>&1   # 自行落盘再取回；取回后删除该临时文件
# 建议：车辆静止、稳定供电；用 mgu-store 的 `deploy/hu connect --hold 900` 建会话后执行。
# 详见 docs/m0-probe-guide.md。
#
# 隐私：输出可能含主机名/MAC/序列号等设备标识。请勿提交进公开仓库；按 mgu-setup 技能要求，
#       日志与设备标识应与公开仓库分离保存。

set -u
[ -d /var/opt ] || { echo "this does not look like an MGU head unit; aborting"; exit 1; }

sec() { printf '\n\n===== %s =====\n' "$1"; }
run() { printf '\n--- $ %s\n' "$1"; sh -c "$1" 2>&1 || echo "(command failed or unsupported: $1)"; }

sec "0. 会话元信息"
run 'date -Is; uptime; cat /proc/version; cat /etc/os-release 2>/dev/null | head -5; uname -a'
run 'cat /proc/sys/kernel/random/boot_id; cat /etc/version 2>/dev/null; cat /etc/mgu-version 2>/dev/null'

sec "1. 仓库自带只读体检（先跑这个）"
run 'node /var/opt/mgu-deploy/mgu-deploy.js check'
run 'node /var/opt/mgu-deploy/mgu-deploy.js status --read-only --json 2>/dev/null | head -80'

sec "2. 运行时与工具链"
run 'systemctl --version | head -1; which node; node --version; which python3; python3 -V 2>/dev/null'
run 'ls -l /var/opt/mgu-python/current/bin/python3 2>/dev/null && /var/opt/mgu-python/current/bin/python3 -V'
run 'which java javac 2>/dev/null; ls -d /usr/lib/jvm 2>/dev/null; echo "--jvm-probe-done--"'
run 'ldd --version 2>/dev/null | head -1; ls -l /lib/ld-linux-x86-64.so.2 2>/dev/null'

sec "3. 文件系统与设备节点（含 TUN / DRM / 输入 / USB）"
run 'ls -l /dev/net/tun /dev/dri /dev/snd /dev/input /dev/video* /dev/bus/usb/*/* /run/wayland 2>/dev/null'
run 'ls /sys/class/drm 2>/dev/null; ls /sys/class/udc 2>/dev/null; cat /proc/devices'
run 'mount | head -40; df -h | head -20'

sec "4. 显示 / GPU / 渲染器 / 视频通道"
run 'ls -l /run/mgu-render/ /run/mgu-renderd/ 2>/dev/null; cat /run/mgu-renderd/inputgate 2>/dev/null'
run 'ls -l /var/opt/mgu-render /var/opt/mgu-renderd 2>/dev/null | head -20'
run 'ls -l /var/opt/mgu-render/current/ 2>/dev/null; cat /var/opt/mgu-render/status.json 2>/dev/null'
run 'ls /var/opt 2>/dev/null | grep -i render; cat /var/opt/*/component.json 2>/dev/null | head -40'
run 'ls -l /dev/shm 2>/dev/null | head -30; ls -l /dev/shm/mgu-video-* 2>/dev/null'
run 'nft list ruleset 2>/dev/null | grep -nE "30567|30570|30571|mgu_render|touchroute"'
run 'systemctl list-units --all 2>/dev/null | grep -iE "render|winston|display|cluster|kombi|hud|carplay|aapd"'

sec "5. H.264 硬解与媒体库（决定视频能否上屏）"
run 'ls -l /dev/video* /dev/dri/* 2>/dev/null; ls -l /usr/lib/dri /usr/lib/x86_64-linux-gnu/dri 2>/dev/null | head -20'
run 'ls /usr/lib /usr/lib64 2>/dev/null | grep -iE "^lib(mfx|va|gst|avcodec|stagefright|omx|drm|EGL|GLES|Nme)" | head -40'
run 'find /usr/lib -maxdepth 3 \( -name "libmfx*" -o -name "libva*" -o -name "libgst*" -o -name "libavcodec*" -o -name "libstagefright*" -o -name "libNme*" \) 2>/dev/null | head -20'
run 'which vainfo gst-launch-1.0 ffmpeg 2>/dev/null; echo "--media-tools-probe-done--"'
run 'ldd /usr/bin/carplay 2>/dev/null | grep -iE "mfx|libva|gst|avcodec|omx|drm|wayland|asound|pulse|Nme"'
run 'ldd /usr/bin/aapd 2>/dev/null | grep -iE "mfx|libva|gst|avcodec|omx|drm|wayland|asound|pulse|Nme"'
run 'ldd /var/opt/mgu-render/current/mgu-renderd 2>/dev/null | grep -iE "mfx|libva|gst|avcodec|omx|drm|wayland|asound|pulse"'
run 'ls /usr/lib /usr/lib64 2>/dev/null | grep -i nme | head -20; grep -rl "Cinemo" /usr/lib 2>/dev/null | head -10'

sec "5b. 硬解能力实测（**只读查询**，只为拿到 profile；不初始化、不解码）"
# vainfo 只向驱动查询能力；不改变任何状态、不占用解码会话
run 'which vainfo gst-inspect-1.0 2>/dev/null; echo "--tools-end--"'
run 'vainfo 2>&1 | head -40; echo "--vainfo-end--"'
run 'ls -l /dev/dri /dev/dri/by-path 2>/dev/null; cat /sys/class/drm/*/device/uevent 2>/dev/null | head -30'
run 'ls -l /usr/lib/dri 2>/dev/null | head -20; strings /usr/lib/libva.so* 2>/dev/null | grep -m3 -E "^libva [0-9]"'
run 'gst-inspect-1.0 --version 2>/dev/null | head -3; echo "--gst-end--"'

sec "6. 加密库（libssl/libcrypto 是否存在、版本是否可用）"
run 'ls -l /usr/lib/libssl.so* /usr/lib/libcrypto.so* /usr/lib64/libssl.so* /usr/lib64/libcrypto.so* 2>/dev/null'
run 'find /usr/lib /usr/lib64 -maxdepth 3 \( -name "libssl.so*" -o -name "libcrypto.so*" -o -name "libmbedtls*" -o -name "libbearssl*" \) 2>/dev/null | head -20'
run 'openssl version -a 2>/dev/null | head -5; echo "--openssl-probe-done--"'
run 'strings /usr/lib/libcrypto.so.1.1 2>/dev/null | grep -m3 -E "^OpenSSL [0-9]" ; echo "--openssl-strings-done--"'

sec "7. 音频（输出 / 焦点 / 麦克风）"
run 'cat /proc/asound/cards /proc/asound/devices 2>/dev/null; ls -l /dev/snd 2>/dev/null'
run 'ls /usr/bin /usr/sbin 2>/dev/null | grep -iE "alsa|aplay|arecord|amixer|pulse|pipewire|pactl"'
run 'find /usr/lib -maxdepth 3 \( -name "libasound*" -o -name "libpulse*" -o -name "libpipewire*" \) 2>/dev/null | head'
run 'ps -ef 2>/dev/null | grep -iE "pulse|pipewire|audio" | grep -v grep'
run 'pactl list short sinks 2>/dev/null; echo "--sinks-end--"; pactl list short sources 2>/dev/null; echo "--sources-end--"'
run 'pactl info 2>/dev/null | head -15'
run 'grep -rIl --include="*.js" --include="*.json" -iE "DiPlay|AudioFocus|audioFocus" /usr/lib/oap-mainapp /var/opt/public/oap 2>/dev/null | head'
run 'ls /usr/lib/oap-mainapp/src-gen 2>/dev/null | head -40'
run 'grep -rIl -iE "audio|media|sound" /usr/lib/oap-mainapp/src-gen 2>/dev/null | head -20'

sec "7b. 音频占用与打开权限（**只查不改**：不播放、不调音量、不启停服务）"
# 谁占着声卡、root 能不能拿到设备节点，决定 M6 走 PulseAudio / ALSA / 私有通路
run 'ls -l /dev/snd 2>/dev/null; id'
run 'fuser -v /dev/snd/* 2>&1 | head -30; echo "--fuser-end--"'
run 'aplay -l 2>&1 | head -20; echo "--aplay-end--"'
run 'ls -l /run/user/*/pulse /run/pulse /var/run/pulse 2>/dev/null; echo "XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-<unset>}"'
run 'cat /proc/asound/card*/pcm*/sub*/status 2>/dev/null | head -40; echo "--pcm-status-end--"'

sec "8. 蓝牙（无线控制通道的前提）"
run 'rfkill list 2>/dev/null; ls -l /sys/class/bluetooth /sys/class/rfkill 2>/dev/null'
run 'ls /usr/bin /usr/sbin /usr/lib 2>/dev/null | grep -iE "bluez|bluetooth|bccmd|btmgmt|hciattach|btattach|brcm" | head -20'
run 'ps -ef 2>/dev/null | grep -iE "bluetooth|bccmd|hciattach|btattach|bluez" | grep -v grep'
run 'ls -l /dev/ttyS* /dev/ttyUSB* /dev/ttyACM* 2>/dev/null | head -20'
run 'cat /sys/class/bluetooth/*/address 2>/dev/null; ls /sys/class/bluetooth 2>/dev/null'
run 'ls /sys/module 2>/dev/null | grep -iE "btusb|bluetooth|hci" | head; which hciconfig bluetoothctl 2>/dev/null; echo "--bt-stack-probe-done--"'

sec "9. 网络：Wi-Fi / CarPlay 占用 / USB 归属 / dongle 驱动"
run 'ls /sys/class/net; iw dev 2>/dev/null'
run 'cat /run/mgu-uplink/status.json 2>/dev/null; ls -l /run/mgu-uplink 2>/dev/null'
run 'ps -ef 2>/dev/null | grep -E "connman|wpa_supplicant|hostapd|carplay|aapd|usbmuxd|wlan" | grep -v grep'
run 'nft list ruleset 2>/dev/null | grep -nE "mgu_uplink|wlan_bridge|p2p" | head -20'
run 'grep -E "wlan|p2p|bridge" /proc/net/dev 2>/dev/null; echo "--netdev-end--"'
run 'lsusb 2>/dev/null || head -80 /sys/kernel/debug/usb/devices 2>/dev/null'
run 'for d in /sys/bus/usb/devices/*/; do echo "== $d"; cat "$d/product" "$d/manufacturer" 2>/dev/null; ls -l "$d" 2>/dev/null | grep -E "driver|interface"; done 2>/dev/null | head -80'
run 'ls -l /usr/bin/carplay /usr/bin/aapd /etc/aapd.conf 2>/dev/null'
run 'ls /etc/hostapd* /etc/wpa_supplicant* /etc/connman 2>/dev/null | head -20'
run 'ip -br addr 2>/dev/null; ip route 2>/dev/null | head -20'
run 'ls /sys/module 2>/dev/null | grep -iE "cfg80211|mac80211|bcmdhd|usbnet|cdc_ncm|cdc_ether" | head'
run 'ls /lib/modules/$(uname -r)/kernel/drivers/net/wireless 2>/dev/null; ls /lib/modules/$(uname -r)/kernel/drivers/bluetooth 2>/dev/null'
run 'modprobe -n -v btusb 2>&1 | head -3; modprobe -n -v cfg80211 2>&1 | head -3; modprobe -n -v cdc_ncm 2>&1 | head -3; modprobe -n -v usbnet 2>&1 | head -3'

sec "9b. 车机自带热点 / supplicant D-Bus / 蓝牙 D-Bus（W1a 路线的关键）"
run 'ip -br addr 2>/dev/null; ip -br addr show wlan_bridge 2>/dev/null'
run 'ls /sys/class/net; for i in $(ls /sys/class/net 2>/dev/null); do printf "%s type=" "$i"; cat "/sys/class/net/$i/type" 2>/dev/null; done'
run 'iw dev 2>/dev/null | grep -E "Interface|type|ssid|channel|addr"'
run 'busctl --system list 2>/dev/null | grep -iE "blue|wpa|connman|network"; echo "--busctl-end--"'
run 'ls /usr/share/dbus-1/system-services 2>/dev/null | head -30'
run 'ls /usr/lib /usr/lib64 2>/dev/null | grep -iE "bluez|wpa_supplicant|libbluetooth" | head'
run 'busctl --system get-property fi.w1.wpa_supplicant1 /fi/w1/wpa_supplicant1 fi.w1.wpa_supplicant1 Interfaces 2>/dev/null; echo "--supplicant-ifaces-end--"'
run 'busctl --system introspect fi.w1.wpa_supplicant1 /fi/w1/wpa_supplicant1 2>/dev/null | head -40'
run 'nft list tables 2>/dev/null | head; nft list ruleset 2>/dev/null | grep -nE "wlan_bridge|firewalldz" | head -20'
run 'ls /var/opt 2>/dev/null; cat /var/opt/mgu-uplink/status.json 2>/dev/null | head -20'

sec "9c. 蓝牙控制器的广播地址与 LE 隐私（**决定无线回连能否成立**）"
# 上游协议要求广播用**公共地址**：手机拿"广播发送地址 + 车型编号"算车机 ID 查信任表。
# 若系统开了 LE 隐私（随机地址），手机去寻呼一个不存在的地址 → 必然超时，而且应用改不了。
# 以下都是**只读查询**：不改控制器状态、不开关广播。
run 'which btmgmt hciconfig bluetoothctl 2>/dev/null; echo "--bt-tools-end--"'
run 'btmgmt info 2>&1 | head -30; echo "--btmgmt-info-end--"'
run 'hciconfig -a 2>/dev/null | head -25; echo "--hciconfig-end--"'
run 'busctl --system get-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Address 2>&1 | head -3'
run 'busctl --system get-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Powered 2>&1 | head -3'
run 'busctl --system introspect org.bluez /org/bluez/hci0 org.bluez.Adapter1 2>/dev/null | head -40'

sec "10. 输入：触摸 / 旋钮 / 方向盘按键"
run 'cat /proc/bus/input/devices 2>/dev/null; ls -l /dev/input /dev/input/by-path 2>/dev/null'
run 'ls -l /run/mgu-renderd/ 2>/dev/null; cat /run/mgu-renderd/inputgate 2>/dev/null'
run 'grep -rl "FrontCCU" /usr/lib/oap-mainapp/src-gen 2>/dev/null | head -10'
run 'systemctl list-units --all 2>/dev/null | grep -iE "input|hmi|FrontCCU"'

sec "11. 现有部署与冲突面（只读）"
run 'ls -l /etc/systemd/system/*.service 2>/dev/null | head -40'
run 'cat /etc/recmgr-restartlist.conf 2>/dev/null'
run 'cat /var/opt/mgu-deploy/restart-requested 2>/dev/null; echo "--restart-requested-end--"'

sec "12. 探测结束"
printf '\n请把以上完整输出（含时间戳）保存为本次 M0 证据，并对照 docs/m0-probe-guide.md §2/§3 填写结论。\n'
printf '提醒：输出可能含设备标识，请勿公开；车机 /tmp 下的中间文件用完后删除。\n'
