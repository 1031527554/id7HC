#!/bin/sh
# env-check.sh — Linux 侧（WSL / 容器）构建环境自检，用于 HiCar-on-MGU 的离车开发。
# 只读：不安装、不修改任何东西。
echo '--- os ---'
head -2 /etc/os-release 2>/dev/null
echo "--- tools ---"
for c in gcc g++ cmake make ninja python3 git java javac curl unzip ar ld; do
  printf '%-8s ' "$c"
  command -v "$c" 2>/dev/null || echo MISS
done
g++ --version 2>/dev/null | head -1
cmake --version 2>/dev/null | head -1
python3 -V 2>/dev/null
echo '--- cpu/mem ---'
nproc 2>/dev/null
free -m 2>/dev/null | head -2
echo '--- net (proxy-relevant) ---'
for u in https://repo1.maven.org/maven2/ https://services.gradle.org/distributions/ https://github.com; do
  printf '%s -> ' "$u"
  curl -sS -m 10 -o /dev/null -w '%{http_code}\n' "$u" 2>&1 || echo fail
done
echo '--- env ---'
env | grep -iE '^(http_proxy|https_proxy|no_proxy)=' || echo 'no proxy vars'
echo '--- docker ---'
docker version --format 'server={{.Server.Version}}' 2>&1 | head -2
