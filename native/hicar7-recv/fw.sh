#!/bin/sh
# fw.sh — 为手机侧控制端口放行（随组件安装的持久化规则，卸载时清理）。
#
# 背景（M0 实测，见 docs/m0-findings.md）：
#   车机 `filter input` 是**白名单式**：wlan_bridge 上只放行 mgu-uplink 等自家端口，其它端口走后面的丢弃路径。
#   手机要主动连到车机上的我们（tcp <port>），所以必须显式放行。
#
# 为什么要"循环复查"而不是开机插一次：firewalldZ 会重载规则，把它刷掉；
#   车机上已有的 sshd-always-on-fw.service 就是每 15 秒复查一次，我们照同样的范式做。
#
# 用法（由 systemd unit 调用）：
#   fw.sh run    <port>   幂等插入 + 每 15 秒复查（前台运行）
#   fw.sh remove <port>   删除我们插入的那条规则（卸载/停止时清理）
#
# 安全边界：只放行**一个** tcp 端口；不动任何其它规则、不改文件、不重载防火墙。
set -u

PORT="${2:-}"
[ -n "$PORT" ] || { echo "fw.sh: 缺少端口参数"; exit 2; }
# 端口必须真的合法：否则 `nft insert ... dport abc` 只会一直失败，
# 而下面的复查循环会**永远安静地转下去**（unit 显示 running、规则其实没有）——真车回放时踩到过 ✗。
case "$PORT" in
  *[!0-9]*) echo "fw.sh: 端口必须是数字：$PORT"; exit 2 ;;
esac
[ "$PORT" -ge 1 ] && [ "$PORT" -le 65535 ] || { echo "fw.sh: 端口超出范围：$PORT"; exit 2; }

# 复查间隔与"连续失败多少次就认输"（可被环境覆盖，便于离车验证）
FW_INTERVAL="${FW_INTERVAL:-15}"
FW_MAX_MISS="${FW_MAX_MISS:-8}"

# 有意不限定网卡（iifname）：车机自带热点/P2P 的接口名在 M0 时还无法确定，
# 限定错接口 = 静默失效。用一个端口 + 不限定网卡，是"窄在端口、宽在接口"的取舍。
CHAIN_IP="ip filter input"
CHAIN_IP6="ip6 filter input"

rule_text() {
  # 与我们插入的那条规则匹配（dport <port> ... accept）
  printf 'dport %s' "$PORT"
}

insert_if_missing() {
  table="$1"; chain="$2"
  if nft -a list chain $table $chain 2>/dev/null | grep -q "$(rule_text)"; then
    return 1   # 已存在
  fi
  nft insert rule $table $chain tcp dport "$PORT" counter accept || return 2
  return 0
}

remove_rule() {
  table="$1"; chain="$2"
  handle=$(nft -a list chain $table $chain 2>/dev/null | grep "$(rule_text)" | head -1 | sed -n 's/.*# handle \([0-9]\{1,\}\).*/\1/p')
  [ -n "$handle" ] || return 1
  nft delete rule $table $chain handle "$handle" || return 2
  return 0
}

case "${1:-}" in
  run)
    echo "fw.sh: 放行 tcp $PORT（每 ${FW_INTERVAL} 秒复查）"
    miss_streak=0
    while :; do
      insert_if_missing $CHAIN_IP ip 2>/dev/null || true
      insert_if_missing $CHAIN_IP6 ip6 2>/dev/null || true
      # 逐条报告状态（只在变化时会被 journal 记下来；这里用一次性输出避免刷屏）
      if nft -a list chain $CHAIN_IP 2>/dev/null | grep -q "$(rule_text)"; then
        ip_state=ok
      else
        ip_state=missing
      fi
      if nft -a list chain $CHAIN_IP6 2>/dev/null | grep -q "$(rule_text)"; then
        ip6_state=ok
      else
        ip6_state=missing
      fi
      if [ "$ip_state" = ok ] && [ "$ip6_state" = ok ]; then
        miss_streak=0
      else
        miss_streak=$((miss_streak + 1))
        echo "fw.sh: 复查：ip=$ip_state ip6=$ip6_state（连续第 $miss_streak 次）"
        if [ "$miss_streak" -ge "$FW_MAX_MISS" ]; then
          # 关键：**不能永远安静地转**。规则放不上（nft 不在/没权限/链名变了）就必须让 unit 变成 failed，
          # 否则手机连不进来，而 `systemctl status` 却显示 running —— 那种"看着正常其实没生效"最难查 ✗。
          echo "fw.sh: 连续 ${miss_streak} 次都没能把 tcp $PORT 的放行规则装上"
          echo "fw.sh: 检查 nft 是否存在/可用、$CHAIN_IP 与 $CHAIN_IP6 链名是否仍存在；退出让 unit 进入 failed"
          exit 1
        fi
      fi
      sleep "$FW_INTERVAL"
    done
    ;;
  remove)
    remove_rule $CHAIN_IP ip && echo "fw.sh: 已删除 ip 规则（tcp $PORT）" || echo "fw.sh: ip 规则本就不在"
    remove_rule $CHAIN_IP6 ip6 && echo "fw.sh: 已删除 ip6 规则（tcp $PORT）" || echo "fw.sh: ip6 规则本就不在"
    ;;
  *)
    echo "usage: fw.sh run|remove <port>"
    exit 2
    ;;
esac
