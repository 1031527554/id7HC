#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# repeat-tests.sh — 重复跑测试二进制，用来发现 flaky 用例（并行/时序相关）。
# 用法： RUNS=8 sh tools/build/repeat-tests.sh
set -eu

HERE=$(cd "$(dirname "$0")/../.." && pwd)
BIN=${BIN:-$HERE/native/hicar7-recv/build/hicar7_tests}
RUNS=${RUNS:-8}

if [ ! -x "$BIN" ]; then
  echo "找不到测试二进制：$BIN（先跑 build-zig.sh）" >&2
  exit 1
fi

i=1
while [ "$i" -le "$RUNS" ]; do
  out=$("$BIN" "$HERE"/native/hicar7-recv/tests/vectors/*.tsv 2>&1 || true)
  summary=$(printf '%s\n' "$out" | grep -E '^[0-9]+ checks,' | head -1)
  fails=$(printf '%s\n' "$out" | grep -E '^FAIL|^\[ FAIL \]' | head -3 | tr '\n' '|')
  printf 'run %s: %s  %s\n' "$i" "$summary" "$fails"
  i=$((i + 1))
done
