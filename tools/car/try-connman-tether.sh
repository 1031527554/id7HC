#!/bin/sh
# 无线 A 方案的**可回滚试验**：起一次 connman 共享热点 → 观察 → **无论如何都关回去** → 确认 CarPlay 能恢复。
#
# 安全设计（这是本脚本的重点）：
#   · 默认**空跑**：不传 --yes 时只打印"将要做什么"，**一个状态都不改**；
#   · 真正执行时 `trap ... EXIT INT TERM` **保证退出前一定 tether off**（Ctrl-C、报错、超时都一样）；
#   · 全程**只**开关 connman 的 tether 开关：不写任何配置、不启停 carplay/aapd、不动网卡属性；
#   · 结尾给"恢复核对"：tether 回到 off、carplay 仍 active，并据此决定退出码。
#
# 用法：
#   sh tools/car/try-connman-tether.sh <SSID> <PASSPHRASE>           # 空跑（只打印计划）
#   sh tools/car/try-connman-tether.sh <SSID> <PASSPHRASE> --yes     # 真的做一次（会自动关回去）
set -u

SSID=${1:-}
PSK=${2:-}
CONFIRM=${3:-}
HOLD_SECONDS=${HOLD_SECONDS:-8}

if [ -z "$SSID" ] || [ -z "$PSK" ]; then
  echo "用法: sh tools/car/try-connman-tether.sh <SSID> <PASSPHRASE> [--yes]"
  echo "  默认空跑；加 --yes 才会真的起一次热点（并自动关回去）"
  exit 2
fi

STATE_DIR=${STATE_DIR:-/tmp/hicar7-tether-try}
mkdir -p "$STATE_DIR" 2>/dev/null || true

say() { printf '%s\n' "$*"; return 0; }
have() { command -v "$1" >/dev/null 2>&1; }

# 车机 sh 是 **busybox**：**没有 coreutils 的 `timeout`** ✗（2026-12-04 真车实测）。
# 有 timeout 就用；**没有就直接前台跑**（这里刻意不做"后台+sleep+kill"）：
#   本脚本会真的开关 tether，安全的关键是 **EXIT trap 里的 `tether off` 一定要跑**；
#   若把 tether on/off 放后台，Ctrl-C/报错时可能"脚本以为关了、命令还在跑"⇒ 竞态 ✗。
#   前台执行下，信号会随进程组一起到命令，trap 再兜一次 ⇒ 与旧行为一致。
tmo() {
  if have timeout; then timeout "$@"; return $?; fi
  while [ $# -gt 0 ]; do
    case "$1" in
      -s|--signal|-k|--kill-after) shift 2 ;;
      --*) shift ;;
      ''|*[!0-9]*) break ;;
      *) shift; break ;;
    esac
  done
  "$@"
}

# 起网前 / 起网后 / 收网后各打一次只读快照（有探针就用它，证据链一次拿齐）
PROBE="$(dirname "$0")/probe-readonly.sh"
snap() {
  if [ -f "$PROBE" ]; then
    sh "$PROBE" snapshot "$1" 2>/dev/null | sed 's/^/  /'
  else
    say "  （没找到 $(basename "$PROBE")，跳过快照 $1）"
  fi
  return 0
}

# ── 只读探测 ────────────────────────────────────────────────────────────────
tether_state() {
  if have connmanctl; then
    tmo 5 connmanctl tether 2>&1 | sed -n 's/^[[:space:]]*wifi:[[:space:]]*//p' | head -1
  elif have busctl; then
    tmo 5 busctl get-property net.connman /net/connman/technology/wifi \
      net.connman.Technology Properties 2>&1 | grep -o 'Tethering" b [a-z]*' | awk '{print $3}' | head -1
  fi
}
carplay_state() {
  # 只取第一行：systemctl 对不存在的单元会同时输出 "inactive" 且返回非零，
  # 直接 `|| echo unknown` 会得到两行（踩过 ✗），这里显式取一行。
  value=$(systemctl is-active carplay 2>/dev/null | head -1)
  [ -n "$value" ] || value=unknown
  printf '%s' "$value"
}

say "== 0. 只读探测 =="
say "  —— 起网前快照 ——"
snap "before-tether-on"
if ! have connmanctl && ! have busctl; then
  say "  既没有 connmanctl 也没有 busctl ⇒ A 方案在这台机器上无法试验（退出码 3）"
  exit 3
fi
say "  工具: $(have connmanctl && echo connmanctl || echo 'busctl(仅能开关、不能指定 SSID/密码)')"
say "  tether 现状: $(tether_state)"
say "  carplay: $(carplay_state)"
if have ip; then
  say "  网卡: $(ip -br link 2>/dev/null | awk '{print $1}' | tr '\n' ' ')"
fi

if [ "$CONFIRM" != "--yes" ]; then
  say ""
  say "== 空跑：下面这些动作**没有执行** =="
  say "  1) connmanctl tether wifi on '$SSID' '<密码>'   （起共享热点；期间原生 Wi-Fi/CarPlay 不可用）"
  say "  2) 等 ${HOLD_SECONDS}s，读回 tether 状态与共享网里车机的 IPv4"
  say "  3) connmanctl tether wifi off                    （无论怎么退出都会执行）"
  say "  4) 核对 carplay 是否照旧 active（= \"不弄坏\" 的验收）"
  say ""
  say "  要真的跑一次：再加一个 --yes"
  exit 0
fi

# ── 真正执行：保证退出前一定关回去 ───────────────────────────────────────────
restore() {
  if have connmanctl; then
    tmo 10 connmanctl tether wifi off >/dev/null 2>&1
  elif have busctl; then
    tmo 10 busctl call net.connman /net/connman/technology/wifi net.connman.Technology \
      SetProperty sv Tethering b false >/dev/null 2>&1
  fi
}
trap 'say "[trap] 收网：tether off"; restore' EXIT INT TERM

say ""
say "== 1. 起共享热点（SSID=$SSID）=="
if have connmanctl; then
  tmo 30 connmanctl tether wifi on "$SSID" "$PSK" 2>&1 | head -6 | sed 's/^/  /'
else
  tmo 30 busctl call net.connman /net/connman/technology/wifi net.connman.Technology \
    SetProperty sv Tethering b true 2>&1 | head -4 | sed 's/^/  /'
  say "  注意：busctl 走法用的是 connman **自己的** tether 配置（无法在这里指定 SSID/密码）"
fi
sleep "$HOLD_SECONDS"

say "== 2. 起网后只读观察 =="
say "  —— 起网后快照（应在 tether 上看到 on，且 CarPlay 可能暂时不可用）——"
snap "after-tether-on"
say "  tether: $(tether_state)   （期望 on/true）"
if have ip; then
  say "  共享网地址（车机侧）:"
  ip -4 -o addr show 2>/dev/null | awk '{print "    " $2, $4}'
fi
say "  carplay: $(carplay_state)   （起网期间可能不是 active —— 这是**预期的互斥**）"
rm -f "$STATE_DIR/after.txt" 2>/dev/null

say "== 3. 收网（trap 也会再兜一次）=="
restore
sleep 3

say "== 4. 恢复核对（\"不弄坏\" 的验收）=="
say "  —— 收网后快照（与 before 对照：tether 回 off、carplay 照旧）——"
snap "after-tether-off"
after=$(tether_state)
car=$(carplay_state)
say "  tether: ${after:-（读不到）}   （期望 off/false）"
say "  carplay: $car   （期望 active/unknown；若 enabled 却没 active，等几分钟再确认）"

rc=0
case "$after" in
  off|false|"") : ;;
  *) say "  ⚠️ tether 似乎没关掉：请手动 connmanctl tether wifi off"; rc=1 ;;
esac
case "$car" in
  active|unknown) : ;;
  *) say "  ⚠️ carplay 不是 active：请人工确认手机上 CarPlay 还能连（必要时 systemctl restart carplay）"; rc=1 ;;
esac

# 自动对照"起网前 vs 收网后"：一眼看出哪些状态变了（tether 回 off、carplay 照旧 = 没弄坏 ✓）
say ""
say "—— 起网前 → 收网后 自动对照 ——"
if [ -f "$PROBE" ]; then
  sh "$PROBE" diff before-tether-on after-tether-off 2>/dev/null | sed 's/^/  /'
fi
say ""
say "try-connman-tether: $([ "$rc" -eq 0 ] && echo OK || echo '有需要人工确认的项')"
exit "$rc"
