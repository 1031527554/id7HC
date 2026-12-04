#!/bin/sh
# wsl-probe2.sh — WSL 侧安装条件自检（只读，不安装）
echo "--- who ---"
id
sudo -n true 2>/dev/null && echo SUDO_OK || echo SUDO_NEEDS_PASSWORD
echo "--- apt sources ---"
grep -hv '^#' /etc/apt/sources.list 2>/dev/null | grep -v '^$' | head -5
ls /etc/apt/sources.list.d 2>/dev/null
echo "--- reachability ---"
for u in http://archive.ubuntu.com/ubuntu/dists/jammy/Release \
         https://mirrors.tuna.tsinghua.edu.cn/ubuntu/dists/jammy/Release \
         https://mirrors.aliyun.com/ubuntu/dists/jammy/Release \
         https://api.adoptium.net/v3/info/available_releases \
         https://ziglang.org/download/index.json; do
  printf '%-70s -> ' "$u"
  curl -sS -m 12 -o /dev/null -w '%{http_code}\n' "$u" 2>&1 || echo fail
done
echo "--- disk ---"
df -h / /mnt/c 2>/dev/null | head -5
