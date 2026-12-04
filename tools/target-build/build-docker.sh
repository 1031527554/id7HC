#!/bin/sh
# build-docker.sh — 路径 (b) 的 Linux/macOS 版本（与本目录 build-docker.ps1 等价）
# 前置：本机有 docker CLI 且 daemon 在跑。宿主机不装编译器，只在容器内装。
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
IMAGE=${IMAGE:-ubuntu:18.04}
mkdir -p "$HERE/out"

echo "== docker server 检查"
docker version --format '{{.Server.Version}} ({{.Server.Os}}/{{.Server.Arch}})'

echo "== 容器内构建（$IMAGE）"
docker run --rm \
    -v "$HERE:/work" -w /work \
    -e SRC=/work/src/target_probe.cpp \
    -e SRC_DIR=/work/src \
    -e OUT=/work/out \
    "$IMAGE" bash /work/container-build.sh 2>&1 | tee "$HERE/out/build-docker.log"
echo "== 日志：$HERE/out/build-docker.log"
