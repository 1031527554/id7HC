#!/bin/sh
# 车机只读核对（阶段 0-2）。**只读**：本脚本不写车机任何文件、不改任何配置、不启停任何服务。
#
# 用法（车机上，root）：
#   sh probe-readonly.sh             # 打屏
#   sh probe-readonly.sh /tmp/probe.out   # 同时写一份（写在 /tmp，收尾请自行删除）
#
# 判据：每项打印 ok / ! / FAIL；结尾给"阻塞项"清单与退出码（0 = 没有阻塞项）。
set -u

# ── snapshot 模式：只读、可对照的紧凑状态块 ─────────────────────────────────
# 用法：sh tools/car/probe-readonly.sh snapshot <标签>
# 用途：在"起网前 / 起网后 / 收网后"各打一次，就有了完整证据链（tether 状态 + CarPlay 是否恢复 +
#       网卡占用 + 我们端口的放行条数 + 组件是否在）。全部只读。
#
# 车机 sh 是 **busybox**：**没有 coreutils 的 `timeout`** ✗（2026-12-04 真车实测：`/bin/sh -> busybox`、
# 没有 timeout 二进制）⇒ 所有超时都必须走下面这个 `tmo()`：有 timeout 就用（PC/WSL 侧防挂死），
# 没有就自己实现（后台跑 + sleep 到点 TERM；车机上有 `sleep`/`kill` ✓）。
# 为什么必须收口：`probe-audio-path.sh` 当初每条命令都写成裸 `timeout` ⇒ 在车上**整份命令全灭**
# （`sh: timeout: not found`）却照样打印结论 —— 典型"假通过" ✗。门禁 `check-oncar-scripts.js` 现在会拦裸用法。
tmo() {
  if command -v timeout >/dev/null 2>&1; then timeout "$@"; return $?; fi
  t_secs=''
  while [ $# -gt 0 ]; do
    case "$1" in
      -s|--signal|-k|--kill-after) shift 2 ;;
      --*) shift ;;
      ''|*[!0-9]*) break ;;
      *) t_secs=$1; shift; break ;;
    esac
  done
  [ -n "$t_secs" ] || { "$@"; return $?; }
  "$@" & t_child=$!
  ( sleep "$t_secs"; kill -TERM "$t_child" 2>/dev/null ) & t_guard=$!
  wait "$t_child"; t_rc=$?
  kill -TERM "$t_guard" 2>/dev/null
  wait "$t_guard" 2>/dev/null
  return "$t_rc"
}

if [ "${1:-}" = "snapshot" ]; then
  tag=${2:-snapshot}
  SNAP_DIR=${SNAP_DIR:-/tmp/hicar7-snap}
  mkdir -p "$SNAP_DIR" 2>/dev/null || true
  # 整块输出**同时**打印并落盘（tee）—— 这样"起网前/后"能自动对照（见下面的 diff 子命令）✓
  {
  echo "== snapshot: $tag =="
  echo "time: $(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null)"
  sn_connmanctl=$(command -v connmanctl 2>/dev/null || echo none)
  sn_busctl=$(command -v busctl 2>/dev/null || echo none)
  echo "tool: connmanctl=$sn_connmanctl busctl=$sn_busctl"
  if [ "$sn_connmanctl" != "none" ]; then
    echo "tether: $(tmo 5 connmanctl tether 2>&1 | sed -n 's/^[[:space:]]*wifi:[[:space:]]*//p' | head -1)"
  elif [ "$sn_busctl" != "none" ]; then
    echo "tether: $(tmo 5 busctl get-property net.connman /net/connman/technology/wifi net.connman.Technology Properties 2>&1 | grep -o 'Tethering" b [a-z]*' | awk '{print $3}' | head -1)"
  fi
  echo "carplay: $(systemctl is-active carplay 2>/dev/null | head -1)"
  echo "aapd: $(systemctl is-active aapd 2>/dev/null | head -1)"
  for sn_i in wlan0 p2p-wlan0-0 p2p-wlan0-1 wlan_bridge; do
    if [ -e "/sys/class/net/$sn_i" ]; then
      echo "iface $sn_i: state=$(cat /sys/class/net/$sn_i/operstate 2>/dev/null) brport=$([ -e /sys/class/net/$sn_i/brport ] && echo yes || echo no)"
    fi
  done
  echo "ipv4: $(ip -4 -o addr show 2>/dev/null | awk '{printf "%s=%s ", $2, $4}')"
  echo "hicar7-unit: $(systemctl list-unit-files 2>/dev/null | grep -c hicar7)"
  echo "nft-41000: $(nft list chain ip filter input 2>/dev/null | grep -c 41000)"
  echo "== snapshot end: $tag =="
  } | tee "$SNAP_DIR/$tag.txt"
  exit 0
fi

# ── diff 模式：把两份快照的差异打出来（纯 shell，不依赖车机上有没有 diff ✗）──
# 用法：sh tools/car/probe-readonly.sh diff <旧标签> <新标签>
if [ "${1:-}" = "diff" ]; then
  SNAP_DIR=${SNAP_DIR:-/tmp/hicar7-snap}
  a=${2:-}; b=${3:-}
  if [ -z "$a" ] || [ -z "$b" ] || [ ! -f "$SNAP_DIR/$a.txt" ] || [ ! -f "$SNAP_DIR/$b.txt" ]; then
    echo "diff: 需要两份已落盘的快照：$SNAP_DIR/$a.txt 与 $SNAP_DIR/$b.txt"
    exit 2
  fi
  echo "== snapshot diff: $a → $b =="
  changed=0
  # 逐行比对 key（冒号前的标签），值不同就打出来
  while IFS= read -r line; do
    key=${line%%:*}
    case "$key" in "=="*|"time") continue ;; esac
    old_line=$(grep -m1 "^$key:" "$SNAP_DIR/$a.txt" 2>/dev/null)
    if [ -n "$old_line" ] && [ "$old_line" != "$line" ]; then
      echo "  $key: ${old_line#*: } → ${line#*: }"
      changed=$((changed + 1))
    fi
  done < "$SNAP_DIR/$b.txt"
  if [ "$changed" -eq 0 ]; then
    echo "  （无差异：状态与 $a 完全一致）"
  else
    echo "  共 $changed 处不同"
  fi
  echo "== diff end =="
  exit 0
fi

OUT=${1:-}
[ -n "$OUT" ] && : > "$OUT" 2>/dev/null || OUT=""

say() {
  printf '%s\n' "$*"
  [ -n "$OUT" ] && printf '%s\n' "$*" >> "$OUT"
  return 0   # 关键：函数必须显式返回 0，否则 `ok … || bad …` 会**两个都打印**（在真车上踩到过）
}
section() { say ""; say "=== $* ==="; }
# 只读执行：带超时（链路不稳），把命令原文也打出来，便于核对"确实没写"
ro() {
  say "  \$ $*"
  tmo 5 sh -c "$*" 2>&1 | sed 's/^/    /' || say "    (命令失败或超时)"
}

blocking=0
ok()   { say "  ok   $1"; }
bad()  { say "  FAIL $1"; blocking=$((blocking + 1)); }
warn() { say "  !    $1"; }

say "hicar7 只读核对 —— 本脚本不写车机任何文件（要落盘请显式传第一个参数）"
say "时间: $(date 2>/dev/null || echo '?')"

section "1. 身份与环境"
ro 'uname -a'
ro 'head -3 /etc/os-release'
ro 'ldd --version | head -1'
ro 'node --version'
ro 'cat /etc/build_info 2>/dev/null | head -5'

section "2. 我们的组件是否已装"
ro 'systemctl is-enabled hicar7-recv hicar7-recv-fw 2>&1'
ro 'systemctl is-active hicar7-recv hicar7-recv-fw 2>&1'
ro 'systemctl cat hicar7-recv 2>/dev/null | grep -E "ExecStart|RuntimeDirectory|Restart"'
ro 'ls -l /run/hicar7-recv/ 2>/dev/null'
# 身份文件在 **current/ 下**（随包文件都装进 versions/<版本>/，根目录只有 current 这个软链）；
# 单元里 --identity 也照此写 ⇒ 这里逐条核对"单元引用的路径是不是真的存在" ✓。
ro 'ls -l /var/opt/hicar7-recv/ /var/opt/hicar7-recv/current/ 2>/dev/null | head -20'
if command -v systemctl >/dev/null 2>&1 && systemctl cat hicar7-recv >/dev/null 2>&1; then
  ok "工具组件已安装（hicar7-recv 单元存在）"
  if [ -r /var/opt/hicar7-recv/current/openhc-identity.json ]; then
    ok "身份文件在 current/ 下（单元 --identity 指的就是这里）✓"
  else
    bad "current/openhc-identity.json 不存在 ⇒ 服务会退出 2（身份文件没随包落位：重装 tool 包）"
  fi
else
  warn "工具组件尚未安装（hicar7-recv 单元不存在）——阶段 2 才需要"
fi

section "2b. 无线静态配置（/etc/default/hicar7-recv）—— 只读"
# 无线模式的参数都从这个文件来（单元用 EnvironmentFile=-/etc/default/hicar7-recv + 空默认值）。
# **不写它就一定走有线** ✓（安全默认），但**无线永远不会被触发** ✗ ⇒ 想用无线必须写它。
ro 'cat /etc/default/hicar7-recv 2>/dev/null | sed -e "s/^/    /" | head -20'
if [ -f /etc/default/hicar7-recv ]; then
  if grep -qE '^[^#]*HICAR7_BLUETOOTH=[0-9A-Fa-f]{2}:[0-9A-Fa-f]{2}:' /etc/default/hicar7-recv 2>/dev/null; then
    ok "/etc/default/hicar7-recv 里有合法的 HICAR7_BLUETOOTH ⇒ 无线可被触发 ✓"
  else
    warn "/etc/default/hicar7-recv 在，但**没有**合法的 HICAR7_BLUETOOTH ⇒ 无线不会被触发（会退回有线）"
  fi
else
  warn "没有 /etc/default/hicar7-recv ⇒ 服务走**有线**（安全默认 ✓）；要无线请照包内 hicar7-recv.default.example 写一份"
fi

section "3. 防火墙：端口放行与计数"
ro 'nft list chain ip filter input 2>&1 | head -40'
ro 'nft list chain ip6 filter input 2>&1 | head -20'
if command -v nft >/dev/null 2>&1 && nft list chain ip filter input 2>/dev/null | grep -q '41000'; then
  ok "input 链里有 41000 的放行规则"
else
  bad "input 链里没有 41000 的放行规则（手机连不进来）"
fi

section "4. VA-API（硬解）"
ro 'ls /usr/include/va/ 2>/dev/null'
ro 'ldconfig -p 2>/dev/null | grep -E "libva|libdrm" | head -6'
ro 'ls -l /dev/dri/ 2>/dev/null'
ro 'ls /usr/lib/dri/ 2>/dev/null | head -8'
if [ -e /dev/dri/renderD128 ]; then ok "有 /dev/dri/renderD128"; else bad "没有 /dev/dri/renderD128（硬解不可用）"; fi

section "5. 音频（ALSA 直连）"
ro 'cat /proc/asound/cards 2>/dev/null'
ro 'ls /dev/snd/ 2>/dev/null | head -12'
ro 'ls /usr/lib/alsa-lib/ 2>/dev/null | head -8'
ro 'grep -c . /proc/asound/pcm 2>/dev/null'

section "5b. 麦克风采集（只读：只看节点/库/占用者，不打开设备、不杀进程）"
# 采集节点：pcmC*D*c。M0 上看到过 pcmC0D2c / pcmC0D3c（/proc/asound/pcm 里标为 "BT Capture 1/2"，
# 是厂商命名、**不代表必须走蓝牙** ✓）。到底哪个接车厢麦克风、是否被厂商栈占着 ⇒ 这次核对要定下来。
ro 'grep -i capture /proc/asound/pcm 2>/dev/null'
ro 'ls -l /dev/snd/pcmC*D*c 2>/dev/null'
# alsa-lib 在不在、导不导出采集用的符号（我们的采集实现缺 snd_pcm_readi 会明确拒绝 ✓，不会假读 ✓）
ro 'ls /usr/lib/libasound.so* /lib/libasound.so* 2>/dev/null'
ro 'readelf -sW $(ls /usr/lib/libasound.so* 2>/dev/null | head -1) 2>/dev/null | grep -c snd_pcm_readi'
# 谁占着采集设备：只看打开的文件描述符（**只读** ✓，不 kill、不改任何东西）
ro 'for p in /proc/[0-9]*; do if ls -l $p/fd 2>/dev/null | grep -q "/dev/snd/pcmC.*c"; then printf "%s %s\n" "$p" "$(tr -d "\000" < $p/cmdline 2>/dev/null)"; fi; done | head -20'
# 有没有 arecord（多数 MGU 不带 alsa-utils ✗）；有的话下一步可以"短采一次"验证（那一步会**打开设备** ⇒ 另行授权 ✓）
ro 'command -v arecord 2>/dev/null || echo "(没有 arecord，符合预期)"'

section "6. 无线（网卡 / 起网工具 / D-Bus）"
ro 'ip -br link 2>/dev/null'
ro 'ls /sys/class/net/'
for dev in $(ls /sys/class/net/ 2>/dev/null); do
  st=$(cat "/sys/class/net/$dev/operstate" 2>/dev/null)
  mac=$(cat "/sys/class/net/$dev/address" 2>/dev/null)
  say "    $dev: state=$st mac=$mac"
done
ro 'ip -4 addr show 2>/dev/null'
ro 'command -v hostapd; hostapd -v 2>&1 | head -2'
ro 'systemctl is-active wpa_supplicant 2>&1'
ro 'ls /run/wpa_supplicant/ 2>/dev/null'
ro 'busctl --list 2>/dev/null | grep -iE "connman|wpa_supplicant" | head -6'

if command -v hostapd >/dev/null 2>&1; then
  ok "hostapd 存在（可选件：A 方案用 connman 共享热点，不依赖它）"
else
  # 2026-12-04 更正：本车 M0 就确认没有 hostapd，而**优先级是无线 A 方案（借 connman 的共享热点）** ⇒
  # "没有 hostapd" **不是阻塞项** ✗（旧文案写"起不了热点"与操作单自相矛盾，会误导上车的人）。
  warn "没有 hostapd（**不是阻塞项**：A 方案借 connman 共享热点起网，见操作单的『无线（A 方案）四步』）"
fi
# 至少有一块无线的以太网口（有 /sys/class/net/*/wireless）
wifi_ifaces=$(for d in /sys/class/net/*/wireless; do [ -d "$d" ] && basename "$(dirname "$d")"; done 2>/dev/null)
[ -n "$wifi_ifaces" ] && ok "无线网卡: $wifi_ifaces" || bad "没发现无线网卡"

section "6b. ⚠️ 原生 Wi-Fi / 无线 CarPlay 占用（能不能开我们的热点看这里）"
# 进程名：**不用 ps** —— 本车 ps 是 BusyBox 1.27.2，`-e/-o/-ef` 全部 invalid option ✗（2026-12-04 实测）
proc_names() { for d in /proc/[0-9]*; do [ -r "$d/comm" ] && cat "$d/comm" 2>/dev/null; done; }
ro 'systemctl is-active carplay 2>&1'
say "  \$ proc_names | grep -E \"hostapd|carplay\"   （/proc 扫描：本车 ps 不支持选项）"
proc_names | grep -E 'hostapd|carplay' | sort -u | sed 's/^/    /'
ro 'for d in /sys/class/net/*/brport; do [ -e "$d" ] && basename "$(dirname "$d")"; done 2>/dev/null'
ro 'cat /run/mgu-uplink/status.json 2>/dev/null | head -24'
bridge_members=$(for d in /sys/class/net/*/brport; do [ -e "$d" ] && basename "$(dirname "$d")"; done 2>/dev/null | tr '\n' ' ')
say "    被桥接的网卡（**不要**在上面开热点）: ${bridge_members:-（无）}"
if proc_names | grep -qx 'hostapd'; then
  warn "车机上已有 hostapd 在跑（可能是原生无线 CarPlay 的热点）：**不要**开我们的热点"
else
  ok "没有别的 hostapd 在跑"
fi
if proc_names | grep -qi carplay || systemctl is-active --quiet carplay 2>/dev/null; then
  warn "carplay 服务/进程在跑：无线 CarPlay 与我们的无线 HiCar **不能共用一块无线电**"
else
  ok "没有 carplay 在跑"
fi

# A 方案（借 connman 的共享热点起网）：工具与当前 tether 状态，全部只读
say "  -- 起网工具（A 方案需要 connmanctl 或 busctl）--"
for tool in connmanctl busctl; do
  if command -v "$tool" >/dev/null 2>&1; then
    ok "有 $tool（$(command -v "$tool")）"
  else
    warn "没有 $tool"
  fi
done
# A 方案真正的阻塞项是这两个工具**一个都没有**（有 hostapd 与否无关）
if command -v connmanctl >/dev/null 2>&1 || command -v busctl >/dev/null 2>&1; then
  ok "起网工具可用（connmanctl 优先，其次 busctl）"
else
  bad "既没有 connmanctl 也没有 busctl（A 方案起不了网 ⇒ 只能走有线）"
fi
if command -v connmanctl >/dev/null 2>&1; then
  say "  \$ connmanctl tether   （只读：看当前状态）"
  tmo 5 connmanctl tether 2>&1 | head -6 | sed 's/^/    /'
elif command -v busctl >/dev/null 2>&1; then
  say "  \$ busctl get-property net.connman …/technology/wifi net.connman.Technology Properties"
  tmo 5 busctl get-property net.connman /net/connman/technology/wifi net.connman.Technology Properties 2>&1 |
    head -4 | sed 's/^/    /'
fi
say "    提醒：共享网的网段与车机地址由 **connman** 决定 ⇒ 起网后服务会**读回真实地址**（与计划值不同会提醒）"

# 直接问服务自己（复用同一份护栏逻辑，只读）：这块网卡现在能不能开热点、为什么不能
RECV=/var/opt/hicar7-recv/current/hicar7-recv

# ── 装机前提：我们声明了 `requires: mgu-deploy 0.7.0`
#    车上版本**更旧**的话，Store 会**直接拒绝安装** ✗ —— 而这在离车时无法预知，必须上车第一眼就看到。
#    （这里只**如实打印**版本、不做字符串比较：`0.10` 与 `0.7` 用字符串比会得出错误结论 ✗）
say "-- 蓝牙线索（协议里"车机蓝牙地址"的取处；应用分区里可能看不到）--"
if [ -d /sys/class/bluetooth ]; then
  say "  /sys/class/bluetooth: $(ls /sys/class/bluetooth 2>/dev/null | head -4 | tr '\n' ' ')"
else
  say "  没有 /sys/class/bluetooth"
fi
if command -v busctl >/dev/null 2>&1; then
  if busctl --list 2>/dev/null | grep -qiE 'bluetooth|bluez'; then
    ok "D-Bus 上有蓝牙服务：$(busctl --list 2>/dev/null | grep -iE 'bluetooth|bluez' | head -2 | tr '\n' ' ')"
  else
    say "  D-Bus 上没有 bluez（⇒ 应用分区里拿不到蓝牙栈）"
  fi
fi
for bt_tool in hciconfig btmgmt bluetoothctl; do
  if command -v "$bt_tool" >/dev/null 2>&1; then
    ok "有 $bt_tool（$(command -v "$bt_tool")）⇒ 可能能读出车机蓝牙地址"
  fi
done
if lsmod 2>/dev/null | grep -qiE 'bluetooth|btusb|hci_'; then
  ok "内核里有蓝牙模块：$(lsmod 2>/dev/null | grep -iE 'bluetooth|btusb|hci_' | head -2 | awk '{print $1}' | tr '\n' ' ')"
else
  say "  内核里没有蓝牙模块（与 M0 一致：应用分区看不到蓝牙栈）"
fi
say "  提示：无线模式需要**车机真实蓝牙地址**（二维码/车机 ID 都用它）。若这里读不到，可从车机 UI 的蓝牙设置页或 TCB 侧取 ✓"

say "-- 装机体系版本（我们的 requires: mgu-deploy 0.7.0）--"

# ── 装机前提 · OAP 生态：**我们的应用**在车机上要用 donor 的 oap-sdk 构建 ⇒ 先看有没有 donor。
#    2026-12-04 更正 ✗→✓：OAP 应用在 **`/var/opt/public/oap/`** 下面，**不在** `/var/opt` 顶层
#    （Store 自己就在 `/var/opt/public/oap/oap_<uid>/`）—— 上一轮只看了顶层与 `hdshare/oap/hu`，
#    于是**误报"Store 不在车机上"** ✗。这里把真正的落位与 donor 线索列出来 ✓。
section "装机前提 · OAP 生态（Store 应用与 donor SDK）"
ro 'ls -1 /var/opt/public/oap 2>/dev/null | head -12'
ro 'for f in /var/opt/public/oap/*/source/package.json; do [ -f "$f" ] && printf "%s  " "$f" && grep -o "\"name\": \"[^\"]*\"" "$f" | head -1; done 2>/dev/null | head -12'
ro 'ls -1d /var/opt/*/current 2>/dev/null | head -20'
oap_apps=$(ls -1 /var/opt/public/oap 2>/dev/null | wc -l | tr -d ' ')
if [ "${oap_apps:-0}" -gt 0 ]; then
  ok "OAP 应用区有 ${oap_apps} 个条目（Store 属于这里；应用安装也会用到这里的 donor）"
else
  warn "OAP 应用区为空（/var/opt/public/oap）：**应用**装之前需要一个提供 oap-sdk 的 donor（Store 自带；也可先装一个带 SDK 的组件）"
fi
say "    说明：应用包是 **build: unit**，由车机 updater **用车上 donor 的 oap-sdk 在车机上构建**（11-07 装 Store 时用的是 ts_diagnostic_service@4.20.2）；上面只列出候选，具体由 updater 自己选 ✓"

# ── 前置能力：renderer ——**我们应用安装的硬前提**（应用声明 `mguNeeds: ["renderer"]`）。
#    ⚠️ **更正（2026-12-10）**：本段以前写"上游在 mgu-render 0.6.29 才加上 `mguProvides: "renderer"`"✗ ——
#    那是当时**浅克隆**造成的误读（`37702a8` 只是该文件在浅历史里首次出现的位置）。在**全量**历史里，
#    `mgu-render/component.json` 从仓库第一个提交（e9da2bd，0.3.0，2026-10-27）**就有** `mguProvides: "renderer"`，
#    0.6.12 / 0.6.25 / 0.6.26 全都有 ✓。与"能力声明"配套的**安装端**支持是 **mgu-deploy/mgu-updater 0.4.0**
#    （`deploy/CHANGELOG.md` 的 "Capabilities: a tool's mguProvides"），实车 0.8.36 ✓ 满足。
#    所以这里判**两件事**：① 声明了 `renderer`（否则 Store 拒绝：`… needs a renderer: install … first`）
#    ② 版本够我们用（NV12 ≥0.6.24、整屏 touch_area ≥0.6.25、多指 ≥0.6.21、grab 部件 ≥0.6.22、alive() ≥0.6.26）。
#    只读：只读 component.json 的 version/mguProvides 两行。
renderer_json=/var/opt/mgu-render/current/component.json
if [ -f "$renderer_json" ]; then
  renderer_ver=$(grep -o '"version"[[:space:]]*:[[:space:]]*"[^"]*"' "$renderer_json" 2>/dev/null | head -1 | grep -o '[0-9][0-9.]*')
  if grep -q 'mguProvides' "$renderer_json" 2>/dev/null && grep -q 'renderer' "$renderer_json" 2>/dev/null; then
    ok "mgu-render 声明了 renderer 能力（version=${renderer_ver:-?}）⇒ 我们的**应用**可以装 ✓"
    # 版本够不够我们用：拆成 major/minor/patch 三个十进制整数比（不用 $(( )) —— 车机是 busybox，避免前导 0 的进制坑）
    v3=$(printf '%s' "${renderer_ver:-}" | sed -n 's/^\([0-9][0-9]*\)\.\([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2 \3/p')
    if [ -n "${v3:-}" ]; then
      set -- $v3
      enough=no
      if [ "$1" -gt 0 ]; then enough=yes; fi
      if [ "$1" -eq 0 ] && [ "$2" -gt 6 ]; then enough=yes; fi
      if [ "$1" -eq 0 ] && [ "$2" -eq 6 ] && [ "$3" -ge 26 ]; then enough=yes; fi
      if [ "$enough" = yes ]; then
        ok "renderer 版本 ${renderer_ver} ≥ 0.6.26 ⇒ 我们要的 NV12/整屏触摸区/多指/控制器分部件/alive() 都有 ✓"
      else
        warn "renderer 版本 ${renderer_ver} < 0.6.26：投屏能力可能不全（NV12 ≥0.6.24、整屏 touch_area ≥0.6.25、alive() ≥0.6.26）。**不阻塞安装**（有线路径仍能跑），但要 60fps/整屏触摸就先把 mgu-render 更新到 ≥0.6.26"
      fi
    else
      warn "读不出 renderer 版本号（原文 '${renderer_ver:-}'）⇒ 人工确认 ≥0.6.26"
    fi
  else
    bad "mgu-render **没有**声明 mguProvides=renderer（version=${renderer_ver:-?}）⇒ 我们的**应用会被 Store 拒绝** ✗；先确认这台车上的 mgu-render 是哪个版本（该声明从最早的 0.3.0 就有）"
  fi
else
  warn "没找到 $renderer_json —— 无法判断 renderer 能力（应用可能装不上；先确认车机上有 mgu-render）"
fi

# ── 动态加载器：我们二进制的 `.interp` 写的是 **/lib/ld-linux-x86-64.so.2**
#    （2026-12-08 车上实测：装 tool 时 check 报 `…/hicar7-recv: not found`，真因是内核找不到解释器 ✗；
#      车机只有 /lib/…（Yocto 系），没有 Debian 布局的 /lib64/… ⇒ 构建已改成用 /lib/… ✓，见 docs/target-build.md §4.0）
if [ -e /lib/ld-linux-x86-64.so.2 ]; then
  ok "有 /lib/ld-linux-x86-64.so.2（$(ls -l /lib/ld-linux-x86-64.so.2 2>/dev/null | sed 's/.*-> //')）⇒ 我们的二进制能跑 ✓"
else
  bad "没有 /lib/ld-linux-x86-64.so.2 ⇒ 我们的二进制会在 check 阶段报 not found ✗（先确认车机加载器在哪条路径）"
fi
if [ -e /lib64/ld-linux-x86-64.so.2 ]; then
  say "    顺带：/lib64/ld-linux-x86-64.so.2 也存在（两种路径都能用 ✓）"
else
  say "    顺带：/lib64/ld-linux-x86-64.so.2 不存在 —— 这正是最初装 tool 失败的原因 ✓（构建已改用 /lib/…）"
fi
# 我们产物实测的 NEEDED = libm.so.6 / libc.so.6 / ld-linux-x86-64.so.2 / libpthread.so.0 / libdl.so.2
# （`sh tools/target-build/verify-elf.sh native/hicar7-recv/build/hicar7-recv` 复现）。只读核对它们都在：
# 缺任何一个，服务在 check/启动阶段就会 `not found`（与最初的解释器那一次同类 ✗）。libm 属"glibc 常规组成、低风险"，
# 但 M0 从未列过共享库清单 ✗ ⇒ 这里补上，上车一次就能定论。
ro 'ldconfig -p 2>/dev/null | grep -E "libm\.so|libc\.so|libpthread\.so|libdl\.so" | head -8'
libs_missing=''
for lib in libm.so.6 libc.so.6 libpthread.so.0 libdl.so.2; do
  found_lib=0
  for d in /lib /lib64 /usr/lib /usr/lib64 /lib/x86_64-linux-gnu /usr/lib/x86_64-linux-gnu; do
    [ -e "$d/$lib" ] && found_lib=1 && break
  done
  if [ "$found_lib" -eq 0 ] && command -v ldconfig >/dev/null 2>&1 && ldconfig -p 2>/dev/null | grep -q "$lib"; then
    found_lib=1
  fi
  [ "$found_lib" -eq 0 ] && libs_missing="$libs_missing $lib"
done
if [ -z "$libs_missing" ]; then
  ok "我们产物要的四个共享库都在（libm.so.6 / libc.so.6 / libpthread.so.0 / libdl.so.2）✓"
else
  bad "缺共享库：$libs_missing ⇒ 我们的二进制跑不起来（构建形态或车机 libc 布局要复核）"
fi

found_deploy=0
for f in /var/opt/mgu-deploy/package.json /usr/lib/node_modules/mgu-deploy/package.json \
         /usr/local/lib/node_modules/mgu-deploy/package.json; do
  if [ -f "$f" ]; then
    found_deploy=1
    ok "$f → $(grep -o '"version"[[:space:]]*:[[:space:]]*"[^"]*"' "$f" | head -1)"
  fi
done
if [ "$found_deploy" -eq 0 ]; then
  warn "没找到 mgu-deploy 的 package.json：请人工确认版本 ≥ 0.7.0（否则 Store 会拒绝安装）"
fi
if [ -d /var/opt/mgu-deploy ]; then
  say "  /var/opt/mgu-deploy: $(ls /var/opt/mgu-deploy 2>/dev/null | head -6 | tr '\n' ' ')"
fi
if command -v recmgr >/dev/null 2>&1; then
  ok "recmgr: $(command -v recmgr)（我们的组件声明了 recmgr 注册）"
else
  warn "没找到 recmgr（组件声明了 recmgr 注册，缺它可能影响安装/卸载）"
fi

if [ -x "$RECV" ]; then
  say "  \$ $RECV --check-radio"
  tmo 5 "$RECV" --check-radio 2>&1 | sed 's/^/    /' || say "    （被拒或失败：见上面那行原因；退出码 3 = 护栏拒绝）"
else
  say "  （没找到 $RECV：组件可能还没装，跳过护栏预判）"
fi


section "7. ⚠️ 上行与网卡的关系（决定起热点会不会挤掉车机自己的网）"
ro 'ip route show default 2>/dev/null'
ro 'ip -4 route 2>/dev/null | head -12'
uplink_dev=$(ip route show default 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="dev") print $(i+1)}' | head -1)
say "    默认上行网卡: ${uplink_dev:-（读不到）}"
if [ -n "${uplink_dev:-}" ]; then
  case " $wifi_ifaces " in
    *" $uplink_dev "*) bad "上行用的正是无线网卡（$uplink_dev）：在它上面开热点会挤掉车机自己的网，先想办法分开" ;;
    *) ok "上行与无线网卡不是同一块（$uplink_dev）" ;;
  esac
else
  warn "读不到默认上行网卡，起热点前请人工确认"
fi

section "8. 权限与运行目录"
ro 'id'
ro 'ls -ld /run /run/hicar7-recv 2>/dev/null'

section "结论"
say "  阻塞项: $blocking"
say "  提示: 本脚本只读；若要落盘请显式传路径，收尾自行删除该文件"
[ "$blocking" -eq 0 ] && say "  probe-readonly: OK（无阻塞项）" || say "  probe-readonly: $blocking 项阻塞（见上面 FAIL）"
[ -n "$OUT" ] && say "  已同时写入: $OUT"
exit $([ "$blocking" -eq 0 ] && echo 0 || echo 1)
