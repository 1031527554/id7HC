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
# **解释器（动态加载器）路径必须写成车机存在的那个** ✗→✓
# 2026-12-08 车上实测：装机时 check 报 `.../hicar7-recv: not found` —— 二进制是动态链接、写死
# `/lib64/ld-linux-x86-64.so.2`，而车机（Yocto 系）实测只有 **`/lib/ld-linux-x86-64.so.2`**（m0 探测：
# `lrwxrwxrwx /lib/ld-linux-x86-64.so.2 -> ld-2.27.so`）⇒ 内核找不到加载器就报 not found ✗（不是权限问题）。
# 车机**一定有** `/lib/...`；它有没有 `/lib64/...` 未知 ⇒ 默认取 `/lib/...` 在两种情况下都成立 ✓。
# 需要改回时：DYNAMIC_LINKER=/lib64/ld-linux-x86-64.so.2 sh build-service-zig.sh ✓
DYNAMIC_LINKER=${DYNAMIC_LINKER:-/lib/ld-linux-x86-64.so.2}
echo "dynamic linker: $DYNAMIC_LINKER"
"$ZIG" c++ -target "$TARGET" -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wl,-s \
  -Wl,--dynamic-linker,"$DYNAMIC_LINKER" \
  -I"$HERE/src" \
  $SRCS "$HERE/src/main.cpp" \
  -o "$OUT/hicar7-recv"

# 本机（WSL/Ubuntu）通常**没有**车机那个 `/lib/ld-linux-x86-64.so.2`（只有 `/lib64/...`）✗ ⇒ 直接跑会
# "not found"。这里显式用本机加载器跑**同一份字节**，只为在离车侧拿到 --version/--selftest 的结论 ✓。
run_bin() {
  if "$OUT/hicar7-recv" "$@" 2>/dev/null; then return 0; fi
  for loader in /lib64/ld-linux-x86-64.so.2 /lib/x86_64-linux-gnu/ld-linux-x86-64.so.2; do
    if [ -x "$loader" ]; then "$loader" "$OUT/hicar7-recv" "$@"; return $?; fi
  done
  echo "（本机没有可用的加载器，跳过运行：$*）" >&2
  return 0
}

echo "==== 产物"
ls -l "$OUT/hicar7-recv"
file "$OUT/hicar7-recv" 2>/dev/null || true
run_bin --version
run_bin --selftest

echo "==== 目标兼容性证据"
VERIFY="$(dirname "$(dirname "$HERE")")/tools/target-build/verify-elf.sh"
if [ -f "$VERIFY" ]; then
  sh "$VERIFY" "$OUT/hicar7-recv" || true
fi
