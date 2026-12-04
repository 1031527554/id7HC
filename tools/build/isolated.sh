#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# isolated.sh — 只编译一部分源码/测试并运行向量，用于**并行开发**：
# 别人正在改的文件是半成品时，不应该把自己的验证卡死。
#
# 用法（在 WSL 里跑）：
#   EXCLUDE="auth/sha512 auth/x25519 auth/ed25519" TEST_EXCLUDE="test_auth_curves" \
#     sh tools/build/isolated.sh
#
# EXCLUDE / TEST_EXCLUDE：空格分隔的子串，匹配到的文件被跳过。
set -eu

HERE=$(cd "$(dirname "$0")/../.." && pwd)
NATIVE="$HERE/native/hicar7-recv"
ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig-lead}
ZIG="$ZIG_ROOT/current/zig"
OUT=${OUT:-$NATIVE/build/hicar7_tests_isolated}
EXCLUDE=${EXCLUDE:-}
TEST_EXCLUDE=${TEST_EXCLUDE:-}

if [ ! -x "$ZIG" ]; then
  echo "找不到 zig: $ZIG" >&2
  exit 1
fi

skipped() {
  _f=$1
  _pats=$2
  for _p in $_pats; do
    case "$_f" in *"$_p"*) return 0 ;; esac
  done
  return 1
}

SRCS=""
for f in $(find "$NATIVE/src" -name '*.cpp' ! -name 'main.cpp' | sort); do
  if ! skipped "$f" "$EXCLUDE"; then SRCS="$SRCS $f"; fi
done
TESTS=""
for f in $(find "$NATIVE/tests" -maxdepth 1 -name 'test_*.cpp' | sort); do
  if ! skipped "$f" "$TEST_EXCLUDE"; then TESTS="$TESTS $f"; fi
done

echo "sources: $(printf '%s' "$SRCS" | wc -w)  tests: $(printf '%s' "$TESTS" | wc -w)"
if [ -n "$EXCLUDE$TEST_EXCLUDE" ]; then
  echo "excluded: src[$EXCLUDE] tests[$TEST_EXCLUDE]"
fi

mkdir -p "$NATIVE/build"
# 并行开发时**必须**用独立的 zig 缓存：默认缓存是全局共享的，两个人同时编译会互相删中间产物
# （见过 `ld.lld: cannot open .../modp.o: No such file or directory`）。
export ZIG_GLOBAL_CACHE_DIR=${ZIG_GLOBAL_CACHE_DIR:-$HOME/.cache/zig-isolated-global}
export ZIG_LOCAL_CACHE_DIR=${ZIG_LOCAL_CACHE_DIR:-$HOME/.cache/zig-isolated-local}
# shellcheck disable=SC2086
"$ZIG" c++ -target x86_64-linux-gnu.2.27 -std=c++17 -O2 -Wall -Wextra -Wpedantic \
  -I"$NATIVE/src" -I"$NATIVE/tests" $SRCS $TESTS -o "$OUT"

echo "==== run ===="
# 自动回放 tests/vectors 下的全部 TSV（新增向量文件不用改这个脚本）
VEC_ARGS=""
for v in "$NATIVE"/tests/vectors/*.tsv; do
  [ -f "$v" ] && VEC_ARGS="$VEC_ARGS $v"
done
# shellcheck disable=SC2086
"$OUT" $VEC_ARGS
