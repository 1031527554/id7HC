#!/bin/sh
# build-zig.sh — 路径 (a)：免安装 Zig 交叉编译到 x86_64-linux-gnu.2.27
#
# 在 Linux（含 WSL）里执行；不需要 root、不需要安装任何系统包。
# 产物写到 $OUT（默认 tools/target-build/out），并自动调用 verify-elf.sh 打印证据。
#
# 用法：
#   sh build-zig.sh                 # 默认 out/ 目录
#   OUT=/tmp/out sh build-zig.sh    # 指定输出目录
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$HERE/out}
ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig}
mkdir -p "$OUT"

sh "$HERE/fetch-zig.sh"
ZIG="$ZIG_ROOT/current/zig"

SRC="$HERE/src/target_probe.cpp"
COMMON="-std=c++17 -O2 -Wall -Wextra -pthread"

echo "==== 工具链"
"$ZIG" version
echo "==== (a1) 动态链接 glibc 2.27：zig c++ -target x86_64-linux-gnu.2.27"
# shellcheck disable=SC2086
"$ZIG" c++ -target x86_64-linux-gnu.2.27 $COMMON "$SRC" -o "$OUT/hicar7-probe-zig-glibc227"

echo "==== (a2) 静态 musl（自包含，不依赖车机 glibc；但无法 dlopen 车机 .so）"
# shellcheck disable=SC2086
"$ZIG" c++ -target x86_64-linux-musl $COMMON -static "$SRC" -o "$OUT/hicar7-probe-zig-musl-static" \
    || echo "(musl 静态构建失败)"

echo "==== (a3) 动态链接 glibc 2.27 + 无调试信息（-g0，体积对照；zig 默认带 debug_info）"
# shellcheck disable=SC2086
"$ZIG" c++ -target x86_64-linux-gnu.2.27 $COMMON -g0 "$SRC" -o "$OUT/hicar7-probe-zig-glibc227-g0"

echo "==== (a4) 同 (a3) 再 strip（对照 mgu-store 16 MiB 包体预算）"
cp "$OUT/hicar7-probe-zig-glibc227-g0" "$OUT/hicar7-probe-zig-glibc227-strip"
strip "$OUT/hicar7-probe-zig-glibc227-strip" || echo "(strip 不可用，跳过)"

echo "==== (a5) 静态 musl 再 strip"
cp "$OUT/hicar7-probe-zig-musl-static" "$OUT/hicar7-probe-zig-musl-static-strip" 2>/dev/null \
    && strip "$OUT/hicar7-probe-zig-musl-static-strip" || echo "(musl 产物缺失，跳过)"

echo "==== 证据"
for f in "$OUT"/hicar7-probe-zig-glibc227 "$OUT"/hicar7-probe-zig-musl-static \
         "$OUT"/hicar7-probe-zig-glibc227-g0 "$OUT"/hicar7-probe-zig-glibc227-strip; do
    [ -f "$f" ] && sh "$HERE/verify-elf.sh" "$f"
done
