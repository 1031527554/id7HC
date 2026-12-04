#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# selfcheck.sh — 构建服务二进制并跑 --selfcheck，校验退出码（0 = 全部通过）。
# 用法： sh tools/build/selfcheck.sh
set -eu

HERE=$(cd "$(dirname "$0")/../.." && pwd)
BIN="$HERE/native/hicar7-recv/build/hicar7-recv"
ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig-lead}

if [ ! -x "$BIN" ]; then
  echo "缺少 $BIN：先在 WSL 里跑 native/hicar7-recv/build-service-zig.sh" >&2
  exit 1
fi

out=$("$BIN" --selfcheck 2>&1)
rc=$?
printf '%s\n' "$out"
echo "----"
if [ "$rc" -eq 0 ]; then
  echo "selfcheck exit code: 0 (OK)"
else
  echo "selfcheck exit code: $rc (FAILED)"
  exit 1
fi
