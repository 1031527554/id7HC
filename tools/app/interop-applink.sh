#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# interop-applink.sh — 用应用侧真的 protocol.js 客户端连服务侧的 --smoke-applink，
# 跨语言验证 docs/app-shell.md §3 的契约（行分隔 JSON / CR / 半行 / 事件形状）。
# 用法： sh tools/app/interop-applink.sh
set -eu

HERE=$(cd "$(dirname "$0")/../.." && pwd)
BIN=${BIN:-$HERE/native/hicar7-recv/build/hicar7-recv}
DIR=$(mktemp -d /tmp/hicar7-interop-XXXXXX)
CONTROL="$DIR/control.sock"
EVENTS="$DIR/events.sock"

if [ ! -x "$BIN" ]; then
  echo "缺少 $BIN：先跑 native/hicar7-recv/build-service-zig.sh" >&2
  exit 1
fi

"$BIN" --smoke-applink "$CONTROL" "$EVENTS" 30 > "$DIR/service.log" 2>&1 &
PID=$!
trap 'kill -TERM $PID 2>/dev/null || true; sleep 0.2; cat "$DIR/service.log"; rm -rf "$DIR"' EXIT

# 等 socket 出现（服务侧建好了才能连）
i=0
while [ ! -S "$CONTROL" ] || [ ! -S "$EVENTS" ]; do
  i=$((i + 1))
  if [ "$i" -gt 50 ]; then
    echo "服务没能在 5 秒内建好 socket" >&2
    exit 1
  fi
  sleep 0.1
done

node "$HERE/tools/app/interop-applink.js" "$CONTROL" "$EVENTS"

echo "---- 服务侧统计"
grep -E "ops=|已监听" "$DIR/service.log" || true
