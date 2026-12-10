#!/bin/sh
# diagnose-install.sh — **只读**：Store 装 hicar7 失败时，一次拿齐"为什么失败"的证据。
#
# 本脚本不写车机、不改配置、不启停服务、不装/卸任何东西；只读文件与只读查询。
# 用法（车机上 root，或由 PC 经 ssh "sh -s" 喂入）：
#   sh diagnose-install.sh
#
# 它按"上游 updater 会拒绝/失败的那些点"逐条取证：
#   ① 前置能力：mgu-render 版本 + 它有没有声明 mguProvides=renderer（**我们应用的硬前提**）
#   ② 组件/updater/Store 的版本（updater 太旧会看不懂 mguNeeds/requires 之类）
#   ③ 已加的源与它的通道（sources.json）
#   ④ updater/Store 的最近日志（失败原因就写在里面）
#   ⑤ 我们组件的落位情况（装到哪一步失败的）
#   ⑥ 车机能不能连上 GitHub 并取到我们那个 catalog（网络失败是另一大类原因）
say() { printf '%s\n' "$*"; }
section() { say ""; say "=== $* ==="; }
# 车机 sh 是 **busybox：没有 coreutils 的 `timeout`** ✗（2026-12-04 实测）⇒ 有则用、没有就自己实现
# （后台跑 + sleep 到点 TERM）—— 否则每条命令都会变成 `timeout: not found` 而**静默什么都没做** ✗。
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
run() { out=$(tmo 20 sh -c "$*" 2>&1); say "  \$ $*"; printf '%s\n' "$out" | head -20 | sed 's/^/    /'; }

section "① 前置能力：renderer（我们应用声明 mguNeeds=[renderer]）"
run 'cat /var/opt/mgu-render/current/component.json 2>/dev/null | grep -E "\"version\"|mguProvides"'
run 'ls -l /var/opt/mgu-render/current 2>/dev/null'
run 'ls -1 /var/opt | grep -E "mgu-|hicar7"'

section "② 版本：updater / deploy / Store"
run 'cat /var/opt/mgu-updater/current/component.json 2>/dev/null | grep -E "\"version\""'
run 'cat /var/opt/mgu-deploy/current/component.json 2>/dev/null | grep -E "\"version\""'
run 'ls -1 /var/opt/public/oap 2>/dev/null | head -6'
run 'for f in /var/opt/public/oap/*/source/package.json; do [ -f "$f" ] && printf "%s  " "$f" && grep -o "\"version\": \"[^\"]*\"" "$f" | head -1; done 2>/dev/null | head -6'

section "③ 已加的源（sources.json：看 owner/repo 与 channel）"
run 'cat /var/opt/mgu-updater/sources.json 2>/dev/null | head -40'

section "④ updater / Store 最近日志（失败原因在这里）"
run 'journalctl -u mgu-updater -n 40 --no-pager 2>/dev/null | tail -25'
run 'journalctl -n 200 --no-pager 2>/dev/null | grep -iE "hicar7|renderer|needs a renderer|does not match|source" | tail -20'

section "④b 部署侧证据（**报错带路径时最有用**：mgu-deploy 的日志/状态/快照）"
run 'ls -la /var/opt/mgu-deploy/ 2>/dev/null | head -20'
run 'cat /var/opt/mgu-deploy/last-verify.json 2>/dev/null | head -12'
run 'cat /var/opt/mgu-deploy/state.json 2>/dev/null | head -20'
run 'ls -lt /var/opt/mgu-deploy/backups 2>/dev/null | head -6'
run 'ls -1 /var/opt/mgu-deploy/backups/* 2>/dev/null | grep -i hicar7 | head -10'
run 'journalctl -n 300 --no-pager 2>/dev/null | grep -iE "mgu-deploy|hicar7|is missing|no such file|cannot|denied|ENOENT" | tail -25'

section "④c updater 的源与缓存（下载/缓存路径类报错）"
run 'cat /var/opt/mgu-updater/sources.json 2>/dev/null'
run 'ls -la /var/opt/mgu-updater 2>/dev/null | head -15'
run 'find /var/opt/mgu-updater -iname "*hicar7*" 2>/dev/null | head -10'

section "⑦ 工具与空间（解包/落盘失败会带路径）"
run 'command -v tar gzip nft systemctl recmgr node'
run 'tar --version 2>&1 | head -2'
run 'busybox 2>&1 | head -1'
run 'df -h /var/opt /tmp / 2>/dev/null'
run 'ls -la /var/opt/mgu-deploy/inplace /var/opt/mgu-deploy/kept 2>/dev/null | head -20'
run 'ls -la /var/opt/hicar7-recv 2>/dev/null | head -20'
run 'cat /var/opt/hicar7-recv/current/component.json 2>/dev/null | head -20'

section "⑧ 二进制能不能真的跑起来（not found 的头号原因：**加载器路径**）"
run 'ls -l /lib/ld-linux-x86-64.so.2 /lib64/ld-linux-x86-64.so.2 2>&1'
run 'ls -l /var/opt/hicar7-recv/current/ 2>/dev/null'
run 'head -c 4096 /var/opt/hicar7-recv/current/hicar7-recv 2>/dev/null | tr -d "\000" | grep -o "/lib[A-Za-z0-9._/-]*ld[A-Za-z0-9._-]*" | head -1'
run '/var/opt/hicar7-recv/current/hicar7-recv --selftest; echo "rc=$?"'
run 'cat /var/opt/hicar7-recv/current/check.sh 2>/dev/null | sed -n "1,12p"'

section "⑤ 我们组件的落位情况"
run 'ls -la /var/opt/hicar7-recv 2>/dev/null || echo "(没有 /var/opt/hicar7-recv —— 装到一半失败或还没开始)"'
run 'ls -1 /etc/systemd/system 2>/dev/null | grep -i hicar7 || echo "(没有 hicar7 单元)"'
run 'nft list chain ip filter input 2>/dev/null | grep -c 41000'

section "⑥ 车机能不能取到我们的源（网络/证书/代理）"
run 'command -v curl wget'
run 'curl -sSI -m 20 https://github.com/1031527554/id7HC/releases/download/catalog/catalog.json 2>&1 | head -3'
run 'wget -q -S -O /dev/null -T 20 https://github.com/1031527554/id7HC/releases/download/catalog/catalog.json 2>&1 | head -6'
run 'curl -sS -m 30 https://github.com/1031527554/id7HC/releases/download/catalog/catalog.json 2>&1 | head -12'

say ""
say "把上面整段贴回来即可定位。判据：① 没有 mguProvides → 应用装不上（这台车上的 mgu-render 该有它，最早 0.3.0 起就有；先确认版本与 component.json）；"
say "④ 里出现 needs a renderer / download does not match / 403/404 → 分别对应能力缺失、资产不符、源或网络不通。"
