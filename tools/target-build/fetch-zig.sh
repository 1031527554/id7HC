#!/bin/sh
# fetch-zig.sh — 免安装获取 Zig 工具链（Linux x86_64），不需要 root，不写系统目录。
#
# 落地位置：$ZIG_ROOT（默认 ~/.cache/hicar7-zig）
# 重复执行会用缓存：index.json 与解压后的目录都在，只有缺失时才下载。
# 输出：把 zig 可执行文件路径写到 $ZIG_ROOT/current/zig。
#
# 前置：curl、tar（xz）、python3、sha256sum。不需要管理员权限。
set -eu

ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig}
# 复现性：默认锁定一个版本；要跟随最新稳定版就设 ZIG_VERSION=latest
ZIG_VERSION=${ZIG_VERSION:-0.17.1}
mkdir -p "$ZIG_ROOT"

INDEX="$ZIG_ROOT/index.json"
if [ ! -s "$INDEX" ]; then
    echo "[fetch-zig] 下载 ziglang.org/download/index.json" >&2
    curl -fsSL https://ziglang.org/download/index.json -o "$INDEX"
fi

# 取指定版本（或最新稳定版）在 x86_64-linux 的 tarball 与 sha256
META=$(ZIG_VERSION="$ZIG_VERSION" python3 - "$INDEX" <<'PY'
import json, os, sys
d = json.load(open(sys.argv[1]))
want = os.environ.get('ZIG_VERSION', 'latest')
stable = sorted([k for k in d if k != 'master'], key=lambda v: [int(x) for x in v.split('.')])[-1]
ver = stable if want in ('', 'latest') else want
if ver not in d:
    raise SystemExit(f"index.json 里没有版本 {ver}（可选：{stable}）")
e = d[ver]['x86_64-linux']
print(e['tarball'])
print(e['shasum'])
print(ver)
PY
)
TARBALL=$(printf '%s\n' "$META" | sed -n 1p)
SHA256=$(printf '%s\n' "$META" | sed -n 2p)
VER=$(printf '%s\n' "$META" | sed -n 3p)

# 已解压过就复用（找带 zig 可执行文件的目录）
EXISTING=$(find "$ZIG_ROOT" -maxdepth 2 -type f -name zig -perm -u+x 2>/dev/null | head -1 || true)
if [ -z "$EXISTING" ]; then
    echo "[fetch-zig] 下载 zig $VER: $TARBALL" >&2
    curl -fsSL "$TARBALL" -o "$ZIG_ROOT/zig.tar.xz"
    echo "[fetch-zig] 校验 sha256" >&2
    echo "$SHA256  $ZIG_ROOT/zig.tar.xz" | sha256sum -c - >&2
    tar -xJf "$ZIG_ROOT/zig.tar.xz" -C "$ZIG_ROOT"
    EXISTING=$(find "$ZIG_ROOT" -maxdepth 2 -type f -name zig -perm -u+x 2>/dev/null | head -1)
    [ -n "$EXISTING" ] || { echo "[fetch-zig] 解压后没找到 zig" >&2; exit 1; }
    rm -f "$ZIG_ROOT/zig.tar.xz"
fi

ZIG_DIR=$(dirname "$EXISTING")
ln -sfn "$ZIG_DIR" "$ZIG_ROOT/current"
echo "[fetch-zig] zig 版本: $("$ZIG_ROOT/current/zig" version)  (路径 $ZIG_ROOT/current/zig)" >&2
