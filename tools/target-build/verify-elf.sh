#!/bin/sh
# verify-elf.sh — 产物的目标保真度证据
#
# 用法：sh verify-elf.sh <ELF>
# 输出：file 判定、程序解释器、NEEDED 动态库、**最高 GLIBC 符号版本**、所有版本名、体积。
#
# 关键：不能只看"出现了 GLIBC_2.2.5 就算兼容"。这里按版本排序取最大值，
# 车机 glibc 2.27 → 最高版本必须 ≤ 2.27。
set -eu

f=${1:?用法: sh verify-elf.sh <ELF>}
[ -f "$f" ] || { echo "找不到文件: $f" >&2; exit 1; }

echo "############ $f"
printf 'size_bytes: %s\n' "$(wc -c < "$f")"
printf 'size_human: %s\n' "$(du -h "$f" | cut -f1)"

echo "---- file(1)"
file "$f" || true

echo "---- readelf -h (关键行)"
readelf -h "$f" | grep -E 'Class:|Data:|Type:|Machine:|OS/ABI:' || true

echo "---- 程序解释器"
INTERP=$(readelf -l "$f" 2>/dev/null | sed -n 's/.*Requesting program interpreter: \(.*\)\]/\1/p' | head -1)
readelf -l "$f" 2>/dev/null | grep -E 'Requesting program interpreter' || echo "(无：静态链接或未设置解释器)"

# **解释器路径是硬性要求**（2026-12-08 车上实测踩到 ✗→✓）：装机时 check 报
#   `.../hicar7-recv: not found` —— 二进制写死 `/lib64/ld-linux-x86-64.so.2`，而车机实测只有
#   **`/lib/ld-linux-x86-64.so.2`**（m0 探测：`/lib/ld-linux-x86-64.so.2 -> ld-2.27.so`）⇒ 内核找不到加载器
#   就报 not found ✗（不是权限问题、也不是文件缺失）。**装机产物（hicar7-recv）必须用 `/lib/...`**；
#   离车测试二进制（hicar7_tests）在本机跑，允许 `/lib64/...` ✓。
case "$(basename "$f")" in
    hicar7-recv)
        if [ -z "$INTERP" ]; then
            printf 'VERDICT(interp): OK（静态链接，无解释器依赖）\n'
        elif [ "$INTERP" = "/lib/ld-linux-x86-64.so.2" ]; then
            printf 'VERDICT(interp): OK（车机实测存在的加载器路径）\n'
        else
            printf 'VERDICT(interp): FAIL（解释器是 %s；车机只有 /lib/ld-linux-x86-64.so.2 ⇒ 装机会报 not found。改用 -Wl,--dynamic-linker,/lib/ld-linux-x86-64.so.2 重建）\n' "$INTERP"
        fi
        ;;
    *)
        printf 'VERDICT(interp): n/a（离车测试二进制：%s）\n' "${INTERP:-静态}"
        ;;
esac

echo "---- NEEDED"
readelf -d "$f" 2>/dev/null | grep NEEDED || echo "(无：静态链接)"

echo "---- 最高 GLIBC 符号版本"
MAX_GLIBC=$(readelf --version-info "$f" 2>/dev/null \
    | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)*' \
    | sort -uV | tail -1 || true)
if [ -n "$MAX_GLIBC" ]; then
    printf 'MAX_GLIBC=%s\n' "$MAX_GLIBC"
    case "$MAX_GLIBC" in
        GLIBC_2.2.5|GLIBC_2.[0-9]|GLIBC_2.1[0-9]|GLIBC_2.2[0-7])
            printf 'VERDICT: OK（<= GLIBC_2.27）\n' ;;
        *)
            printf 'VERDICT: FAIL（> GLIBC_2.27，车机跑不了）\n' ;;
    esac
else
    echo "(没有 GLIBC 版本需求：可能是静态链接或非 glibc 产物)"
fi

echo "---- 全部版本名（去重排序）"
readelf --version-info "$f" 2>/dev/null | awk '/^ *Name: /{print $NF}' | grep -vE '^$' | sort -uV || true

echo "---- 其他 ABI 版本需求（GLIBCXX / CXXABI / LIBCXX / GLIBC 家族）"
readelf --version-info "$f" 2>/dev/null \
    | grep -oE '(GLIBCXX|CXXABI|LIBCXX|GOMP|GLIBC)_[0-9]+(\.[0-9]+)*' \
    | sort -uV | tail -5 || echo "(无)"

echo "---- 动态符号里出现版本化符号的样例（最多 5 条）"
readelf --dyn-syms -W "$f" 2>/dev/null | awk '$0 ~ /@/ {print $8; c++} c>=5 {exit}' || true
echo "############ done"
