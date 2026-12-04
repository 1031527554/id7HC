#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# build-service-zig.sh — 构建 hicar7-recv **服务二进制**（车机目标），供打包验证与后续上车使用。
#
# 与 build-zig.sh（跑单元测试）分开：这个脚本产出 component.json 里 files[] 指向的那个 ELF。
# 源文件用通配，新增模块自动纳入。
#
# 用法：ZIG_ROOT=... sh native/hicar7-recv/build-service-zig.sh
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig}
OUT=${OUT:-$HERE/build}
TARGET=${TARGET:-x86_64-linux-gnu.2.27}
ZIG="$ZIG_ROOT/current/zig"

if [ ! -x "$ZIG" ]; then
  echo "找不到 zig：$ZIG（先跑 tools/target-build/fetch-zig.sh）" >&2
  exit 1
fi

mkdir -p "$OUT"

echo "==== 工具链: $("$ZIG" version)  目标: $TARGET"
# 源文件用 find 收集（src/common、src/nearby、后续 slices 自动纳入），main.cpp 单独加。
# EXCLUDE 可排除别人正在改的目录（半成品不该卡住本机构建），用法：EXCLUDE="dmsdp/" sh ...
EXCLUDE=${EXCLUDE:-}
SRCS=""
for f in $(find "$HERE/src" -name '*.cpp' ! -name 'main.cpp' | sort); do
  skip=0
  for pat in $EXCLUDE; do
    case "$f" in *"$pat"*) skip=1 ;; esac
  done
  [ $skip -eq 0 ] && SRCS="$SRCS $f"
done
if [ -n "$EXCLUDE" ]; then
  echo "excluded: $EXCLUDE"
fi
# shellcheck disable=SC2086
"$ZIG" c++ -target "$TARGET" -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wl,-s \
  -I"$HERE/src" \
  $SRCS "$HERE/src/main.cpp" \
  -o "$OUT/hicar7-recv"

echo "==== 产物"
ls -l "$OUT/hicar7-recv"
file "$OUT/hicar7-recv" 2>/dev/null || true
"$OUT/hicar7-recv" --version
"$OUT/hicar7-recv" --selftest

echo "==== 目标兼容性证据"
VERIFY="$(dirname "$(dirname "$HERE")")/tools/target-build/verify-elf.sh"
if [ -f "$VERIFY" ]; then
  sh "$VERIFY" "$OUT/hicar7-recv" || true
fi
