#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# smoke-service.sh — 构建服务二进制并跑 `--smoke-listen` 自检：
# 用**真环回 socket** 验证"服务二进制 + 会话契约 + I/O 执行器"这条链路。
#
# 用法： sh tools/build/smoke-service.sh
# 可选： PORT=41999 EXCLUDE="nearby/" （排除别人正在改的文件，避免半成品把自检卡住）
set -eu

HERE=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE="$HERE/native/hicar7-recv"
ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig-lead}
ZIG="$ZIG_ROOT/current/zig"
OUT=${OUT:-$NATIVE/build/hicar7-recv-smoke}
PORT=${PORT:-41999}
EXCLUDE=${EXCLUDE:-}
LOG=${LOG:-$NATIVE/build/smoke-service.log}

if [ ! -x "$ZIG" ]; then
  echo "找不到 zig: $ZIG" >&2
  exit 1
fi

# 独立 zig 缓存（并行开发时共享缓存会互相删中间产物）
export ZIG_GLOBAL_CACHE_DIR=${ZIG_GLOBAL_CACHE_DIR:-$HOME/.cache/zig-isolated-global}
export ZIG_LOCAL_CACHE_DIR=${ZIG_LOCAL_CACHE_DIR:-$HOME/.cache/zig-isolated-local}

SRCS=""
for f in $(find "$NATIVE/src" -name '*.cpp' ! -name 'main.cpp' | sort); do
  skip=0
  for pat in $EXCLUDE; do
    case "$f" in *"$pat"*) skip=1 ;; esac
  done
  [ $skip -eq 0 ] && SRCS="$SRCS $f"
done

mkdir -p "$NATIVE/build"
# shellcheck disable=SC2086
"$ZIG" c++ -target x86_64-linux-gnu.2.27 -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wl,-s \
  -I"$NATIVE/src" $SRCS "$NATIVE/src/main.cpp" -o "$OUT"

echo "==== 启动自检服务（监听 127.0.0.1:$PORT）"
"$OUT" --smoke-listen "$PORT" > "$LOG" 2>&1 &
PID=$!
# 等服务把监听开起来（真实项目里由 ControlListening 事件通知；脚本里短暂等待）
sleep 1

echo "==== 客户端（真环回）"
python3 - "$PORT" <<'PY'
import socket, sys
port = int(sys.argv[1])
s = socket.create_connection(("127.0.0.1", port), timeout=5)
greeting = s.recv(200)
print("greeting:", greeting.decode().strip())
assert b"hicar7-recv smoke: connected" in greeting, greeting
payload = b"ping-12345"
s.sendall(payload)
echo = s.recv(200)
print("echo:", echo.decode().strip())
assert echo == payload, (echo, payload)
s.close()
print("client ok")
PY

# 客户端关闭后会话应自行收尾（PEER_CLOSED → Ended）
for _ in 1 2 3 4 5 6 7 8 9 10; do
  kill -0 "$PID" 2>/dev/null || break
  sleep 0.3
done
if kill -0 "$PID" 2>/dev/null; then
  echo "(会话未自行结束，发 SIGTERM)"
  kill -TERM "$PID"
fi
wait "$PID" || true

echo "==== 服务日志"
cat "$LOG"

echo "==== 断言"
grep -q "ControlListening($PORT)" "$LOG" || { echo "FAIL: 没有 ControlListening"; exit 1; }
grep -q "PhoneConnected(127.0.0.1)" "$LOG" || { echo "FAIL: 没有 PhoneConnected"; exit 1; }
grep -q "Ended(" "$LOG" || { echo "FAIL: 没有 Ended"; exit 1; }
grep -q "smoke session ended cleanly" "$LOG" || { echo "FAIL: 没有干净收尾"; exit 1; }
echo "SMOKE OK"
