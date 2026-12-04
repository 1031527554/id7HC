#!/bin/sh
# analyze-size.sh — 产物体积与段构成，回答"为什么必须 strip""16 MiB 预算还剩多少"
#
# 用法：sh analyze-size.sh [out目录]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/out}

printf '%-38s %12s %8s %12s %14s\n' "artifact" "bytes" "human" "text+data" "非代码~"
for f in "$OUT"/hicar7-probe-*; do
    [ -f "$f" ] || continue
    bytes=$(wc -c < "$f")
    human=$(du -h "$f" | cut -f1)
    # size(1)：text+data 是文件里真正被加载的代码与已初始化数据；bss 不占文件
    td=$(size "$f" 2>/dev/null | awk 'NR==2{print $1+$2}')
    [ -n "$td" ] || td=0
    overhead=$((bytes - td))
    printf '%-38s %12s %8s %12s %14s\n' "$(basename "$f")" "$bytes" "$human" "$td" "$overhead"
done

echo
echo "16 MiB 预算 = 16777216 bytes；上面每行 bytes 是未压缩的 ELF 体积，服务包（tgz）还会再压缩。"
