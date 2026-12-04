#!/bin/sh
# 只读取证：**车机自带的 CarPlay / CarLife 是怎么把声音送到喇叭的**。
#
# 为什么写它：MGU 上没有 PulseAudio/PipeWire，第三方应用要出声只能走厂商插件 **SmartX**
# （`libasound_module_pcm_smartx.so`）。公开实战里 iDrive 7 有人成功写出声的 PCM 名是
#   plug:smartx:CarLifeMedia_CF_48_STEREO     ← 这名字说明车机**本来就为"手机投屏音频"留了 sink**
# 所以最省事的路子就是：**照车机自己的 CarPlay/CarLife 抄** —— 看它写哪个 PCM、要不要音频焦点、几声道。
# 本脚本**只读**：不写文件、不改配置、不启停服务、不打开音频设备、不发网络请求。
#
# 用法（车机上 root）：
#   sh probe-audio-path.sh            # 打屏
#   sh probe-audio-path.sh /tmp/audio.out
#
# 判据：每项打印 ok / ! / FAIL；结尾给"结论：这三种可能"与要抄的下一步。

# ── 只读执行（带超时；把命令原文也打出来，便于核对"确实没写"）─────────────
say() { printf '%s\n' "$*"; }
section() { say ""; say "=== $* ==="; }
# 车机 sh 是 **busybox**：**没有 coreutils 的 `timeout`** ✗（2026-12-04 真车实测）⇒ 必须有兜底，
# 否则整份探针会"命令全灭却照样打印结论"（本脚本当初就是这么假通过的 ✗）。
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

got=0; empty=0; notfound=0
ro() {
  say "\$ $*"
  out=$(tmo 20 sh -c "$*" 2>&1); rc=$?
  if [ -n "$out" ]; then
    printf '%s\n' "$out" | head -40 | sed 's/^/    /'
    got=$((got + 1))
    case "$out" in *"not found"*) notfound=$((notfound + 1)) ;; esac
  else
    say "    (无输出；rc=$rc)"
    empty=$((empty + 1))
  fi
}
note() { say "  · $*"; }

OUT=${1:-}
if [ -n "$OUT" ]; then
  # 只写调用方**显式指定**的路径（默认不写任何文件）——并且只写一次，避免脚本体再写
  exec > "$OUT" 2>&1
fi

say "只读取证：车机自带 CarPlay / CarLife 的音频通路（SmartX）"
say "本脚本不写车机、不改配置、不启停服务、不打开音频设备。"

# ── 1. ALSA 配置里的 SmartX sink 名单（**最关键**：三通道叫什么就看这里）──
section "1. ALSA 配置里的 smartx PCM 名（希望看到 smartx:<Sink> 的完整列表）"
ro 'ls -l /usr/lib/libasound_module_*smartx* /usr/lib/*/libasound_module_*smartx* 2>/dev/null'
ro 'ls /usr/share/alsa/ 2>/dev/null'
ro "grep -rhoE 'smartx:[A-Za-z0-9_]+' /usr/share/alsa /etc 2>/dev/null | sort -u"
ro "grep -rl 'smartx' /usr/share/alsa /etc 2>/dev/null | head -20"
ro "grep -rh -A6 'smartx' /usr/share/alsa/alsa.conf /usr/share/alsa/pcm/*.conf 2>/dev/null | head -60"
note "① 若能列出多个 sink（如 ...Media... / ...Navigation... / ...Voice...）⇒ **三通道就是它们**，我们的路由直接照名字映射 ✓"
note "② 若只有一个 CarLife/Media sink ⇒ 车机上三路本来就混在一条里，我们只需保证自己不把三路搅乱 ✓"

# ── 1b. 本车已知名字（M0 实测 2026-11-27：Harman 系统 ✓ + CarLife 媒体库 ✓ + smartx 插件 ✓）──
section "1b. 本车已知的音频件（对着 M0 实测核一遍，并挖出 sink 名）"
ro 'ls -l /usr/lib/alsa-lib/libasound_module_*smartx* 2>/dev/null'
ro 'ls -l /usr/lib/libCarLifeMedia.so 2>/dev/null'
ro 'if command -v strings >/dev/null 2>&1 && [ -f /usr/lib/libCarLifeMedia.so ]; then strings /usr/lib/libCarLifeMedia.so | grep -iE "smartx:|CarLife|CF_48|STEREO|MULTICHANNEL" | sort -u | head -25; else echo "(没有 strings 或没有该库)"; fi'
ro 'ls -l /usr/lib/libcom.harman.infotainment.entertainment.audio.dsp.dspcontrol.*.so* 2>/dev/null | head -12'
ro 'if command -v strings >/dev/null 2>&1; then strings /usr/lib/libcom.harman.infotainment.entertainment.audio.dsp.dspcontrol.proxy.someip.so.* 2>/dev/null | grep -iE "getAudioFocus|AudioFocus|DspControl|focus" | sort -u | head -20; else echo "(没有 strings)"; fi'
ro 'ls -l /etc/asound.conf /usr/share/alsa/alsa.conf /usr/share/alsa/alsa.conf.d /usr/lib/alsa-lib 2>/dev/null | head -24'
note "本车 M0 已确认：smartx 插件在 /usr/lib/alsa-lib/ ✓；**libCarLifeMedia.so 在 /usr/lib/** ✓（外部 iD7 成功那条 sink 名就是它）；Harman 音频 DSP 控制是 **SOME/IP 服务** ✓"
note "⇒ 第 1 段若能把 smartx:<Sink> 名字列全，就直接知道：CarLife 那条叫什么、三通道各有几条 ✓"

# ── 2. aplay 能看到的 PCM（有 alsa-utils 才有）──────────────────────────
section "2. aplay -L / -l（多数 MGU 不带 alsa-utils，缺了不算问题）"
ro 'command -v aplay || echo "(没有 aplay)"'
ro 'aplay -L 2>/dev/null | grep -iE "smartx|default|surround" | head -30'
ro 'aplay -l 2>/dev/null | head -20'

# ── 3. 车机自己谁在出声：进程 + 它打开的设备/映射/命令行 ────────────────
section "3. 车机音频相关进程（CarPlay/CarLife/Cinemo/mediaengine/mediaapp）"
# **不用 ps**：本车 ps 是 BusyBox 1.27.2，`-e/-o/-ef` 全是 invalid option ✗
#（2026-12-04 实测：旧写法 `ps -eo …` **没有任何输出** ⇒ 这两段本来是瞎的，还看不出来）
proc_scan() {
  for d in /proc/[0-9]*; do
    n=$(cat "$d/comm" 2>/dev/null) || continue
    c=$(tr '\000' ' ' < "$d/cmdline" 2>/dev/null)
    for want in carplay aapd carlife cinemo mediaengine mediaapp vsomeip pulse pipewire; do
      case "$n $c" in *"$want"*) echo "${d#/proc/} $n $c"; break ;; esac
    done
  done
}
say "\$ proc_scan（/proc 扫描：本车 ps 不支持选项）"
proc_scan | head -30 | sed 's/^/    /'
section "3b. 这些进程打开的设备与库（看它写哪个 PCM / 有没有 smartx）"
for d in /proc/[0-9]*; do
  c=$(tr '\000' ' ' < "$d/cmdline" 2>/dev/null); [ -n "$c" ] || continue
  case "$c" in *carplay*|*aapd*|*carlife*|*cinemo*|*mediaengine*|*mediaapp*) ;; *) continue ;; esac
  echo "    --- pid ${d#/proc/} $c ---"
  ls -l "$d/fd" 2>/dev/null | grep -E '/dev/snd|shm|smartx' | head -8 | sed 's/^/      /'
  grep -m3 -iE 'smartx|Nme|Cinemo' "$d/maps" 2>/dev/null | sed 's/^/      /'
done
section "3c. 共享内存（公开实战说 SmartX 用的是 shm 缓冲）"
ro 'ls -l /dev/shm/ 2>/dev/null | head -30'

# ── 4. 厂商库里直接找 sink 名（最直接的"抄作业"）───────────────────────
section "4. 在厂商库/二进制里搜 smartx 的 PCM 名与焦点接口（只读 strings）"
ro 'command -v strings >/dev/null 2>&1 && echo "有 strings" || echo "(没有 strings)"'
ro 'for f in $(ls /usr/lib/*Nme* /usr/lib/*cinemo* /usr/lib/*Cinemo* 2>/dev/null | head -8); do echo "--- $f ---"; strings "$f" 2>/dev/null | grep -iE "smartx:|CarLife|getAudioFocus|AudioSink" | sort -u | head -12; done'
ro 'for f in /usr/bin/* /usr/sbin/*; do strings "$f" 2>/dev/null | grep -qiE "smartx:Car|smartx:Media" && echo "命中: $f"; done 2>/dev/null | head -10'

# ── 5. 音频焦点机制（公开实战：不开焦点，SmartX 缓冲不排空）─────────────
section "5. 音频焦点：SOME/IP DynamicMediaPlayer（0xB0C0）与 vSomeIP 配置"
ro "grep -rlE 'B0C0|b0c0' /etc /usr/share 2>/dev/null | head -10"
ro "grep -rlE 'DynamicMediaPlayer|getAudioFocus' /etc /usr/share 2>/dev/null | head -10"
ro "ls -l /etc/vsomeip* /etc/*vsomeip* 2>/dev/null; ls -l /usr/share/*vsomeip* 2>/dev/null"
ro 'ss -lntp 2>/dev/null | grep -E "3250[1-4]" || netstat -lntp 2>/dev/null | grep -E "3250[1-4]" || echo "(没有 ss/netstat：换用 /proc/net/tcp 看端口)"'
ro 'grep -iE "3250[1-4]" /proc/net/tcp 2>/dev/null | head -6'

# ── 6. 车机自己的音频配置/单元（CarPlay 的音频路由可能写在里面）─────────
section "6. carplay / aapd 的配置与 systemd 单元（看有没有音频设备参数）"
ro 'ls -l /etc/aapd.conf /etc/*carplay* /etc/aapd.d 2>/dev/null'
ro 'grep -iE "audio|sound|smartx|pcm" /etc/aapd.conf 2>/dev/null | head -20'
ro 'systemctl cat carplay.service 2>/dev/null | grep -iE "ExecStart|Environment" | head -10'
ro 'systemctl cat aapd.service 2>/dev/null | grep -iE "ExecStart|Environment" | head -10'
ro 'systemctl status carplay --no-pager 2>/dev/null | head -6'

# ── 7. 声卡与 PCM 现状（已有 5 段，这里只补"谁在占播放口"）─────────────
section "7. 播放 PCM 与占用者（只读）"
ro 'grep -iE "playback" /proc/asound/pcm 2>/dev/null'
ro 'for p in /proc/[0-9]*; do if ls -l $p/fd 2>/dev/null | grep -q "/dev/snd/pcmC.*p"; then printf "%s %s\n" "$p" "$(tr -d "\000" < $p/cmdline 2>/dev/null)"; fi; done | head -20'

# ── 数据完整性：先证明"这次真的拿到了数据"，再谈 A/B/C（否则就是假通过 ✗）─────
section "数据完整性（防止假通过）"
say "  有输出的命令: ${got} 段；无输出: ${empty} 段；输出里出现 'not found': ${notfound} 段"
if [ "$notfound" -gt 0 ] || [ "$got" -eq 0 ]; then
  say "  ✗✗ 本探针没有拿到可用数据 —— **不要**据下面的 A/B/C 下结论（先修命令/工具再看）"
else
  say "  ok 拿到了数据（可以据下面 A/B/C 对号）"
fi

# ── 结论：三种可能，对应三种抄法 ───────────────────────────────────────
section "结论（按第 1、4、5 段的实际输出对号）"
note "A) 第 1 段列出多个 smartx sink ⇒ 直接把 HiCar 三路映射到对应 sink；我们只需要把 --audio-device 指过去 ✓"
note "B) 只列出 CarLife/Media 类 sink ⇒ 先写这一个（iDrive 7 有外部成功案例：plug:smartx:CarLifeMedia_CF_48_STEREO，48k/S16/立体声）"
note "    并在我们这边自己混音（媒体+导航+语音），不指望车机分通道 ✓"
note "C) 第 4 段在厂商库里能看到更具体的名字/参数 ⇒ 优先照它的写法（最接近'车机自己的实现'）"
note "另：第 5 段若能确认焦点机制存在，需再判断'不开焦点能不能出声'（外部案例里 ID7 用 CarLifeMedia sink 是能出声的，代价是没有媒体控件）"
note "注意：本脚本不改任何东西；真要试写 PCM 属于另一件事，必须单独授权 ✓"

say ""
say "（本脚本只读；输出请贴回，用来决定 A/B/C 哪条路。）"
