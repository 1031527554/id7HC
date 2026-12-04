#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# build-zig.sh — 用免安装 zig 构建并运行 hicar7-recv 的**离车**测试。
#
# 目标：x86_64-linux-gnu.2.27（车机 glibc），在 WSL/Linux 里执行；不需要 root、不需要 cmake。
# 依赖：tools/target-build/fetch-zig.sh 已经把 zig 放到 $ZIG_ROOT。
#
# 用法：
#   sh native/hicar7-recv/build-zig.sh              # 构建 + 跑单元测试 + 回放向量
#   TARGET=x86_64-linux-musl sh .../build-zig.sh    # 换目标（自包含静态）
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig}
OUT=${OUT:-$HERE/build}
TARGET=${TARGET:-x86_64-linux-gnu.2.27}
ZIG="$ZIG_ROOT/current/zig"

if [ ! -x "$ZIG" ]; then
  echo "找不到 zig：$ZIG" >&2
  echo "先跑： sh $(dirname "$(dirname "$HERE")")/tools/target-build/fetch-zig.sh" >&2
  exit 1
fi

mkdir -p "$OUT"

# 库源码：收集 src/ 下的全部 .cpp（排除服务入口 main.cpp），新增模块目录自动纳入
LIB_SRCS=""
for f in $(find "$HERE/src" -name '*.cpp' ! -name 'main.cpp' | sort); do
  LIB_SRCS="$LIB_SRCS $f"
done

# 测试源码：tests 下的全部 test_*.cpp
TEST_SRCS=""
for f in $(find "$HERE/tests" -maxdepth 1 -name 'test_*.cpp' | sort); do
  TEST_SRCS="$TEST_SRCS $f"
done

echo "==== 工具链: $("$ZIG" version)  目标: $TARGET"
# shellcheck disable=SC2086
"$ZIG" c++ -target "$TARGET" -std=c++17 -O2 -Wall -Wextra -Wpedantic \
  -I"$HERE/src" -I"$HERE/tests" \
  $LIB_SRCS $TEST_SRCS \
  -o "$OUT/hicar7_tests"

echo "==== 构建产物"
ls -l "$OUT/hicar7_tests"
file "$OUT/hicar7_tests" 2>/dev/null || true

echo "==== 运行（单元测试 + 向量回放）"
# 回放 tests/vectors 下的全部 TSV（种子向量 + oracle 机器导出向量）
VEC_ARGS=""
for f in "$HERE/tests/vectors"/*.tsv; do
  [ -f "$f" ] && VEC_ARGS="$VEC_ARGS $f"
done
# shellcheck disable=SC2086
"$OUT/hicar7_tests" $VEC_ARGS

echo "==== 目标兼容性证据（GLIBC 符号版本）"
VERIFY="$(dirname "$(dirname "$HERE")")/tools/target-build/verify-elf.sh"
if [ -f "$VERIFY" ]; then
  sh "$VERIFY" "$OUT/hicar7_tests" || true
else
  echo "(verify-elf.sh 不在，跳过；可用 readelf --version-info 自查)"
  readelf --version-info "$OUT/hicar7_tests" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -5 || true
fi
