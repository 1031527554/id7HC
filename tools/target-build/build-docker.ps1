# build-docker.ps1 — 路径 (b)：Windows 侧用 Docker Desktop 在 ubuntu:18.04（glibc 2.27）里构建
#
# 前置：Docker Desktop 已启动（docker version 能看到 Server）。宿主机只跑 docker.exe，不装编译器。
# 用法：powershell -ExecutionPolicy Bypass -File build-docker.ps1
#       powershell -ExecutionPolicy Bypass -File build-docker.ps1 -Image ubuntu:18.04
param(
    [string]$Image = "ubuntu:18.04"
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$mount = ($here -replace '\\', '/')
if (-not (Test-Path "$here\out")) { New-Item -ItemType Directory -Path "$here\out" | Out-Null }

Write-Host "== docker server 检查"
docker version --format '{{.Server.Version}} ({{.Server.Os}}/{{.Server.Arch}})' 2>&1
if ($LASTEXITCODE -ne 0) { Write-Error "Docker daemon 没在跑：先启动 Docker Desktop 再试"; exit 1 }

Write-Host "== 容器内构建（$Image）"
docker run --rm `
    -v "${mount}:/work" -w /work `
    -e SRC=/work/src/target_probe.cpp `
    -e SRC_DIR=/work/src `
    -e OUT=/work/out `
    $Image bash /work/container-build.sh 2>&1 |
    Tee-Object -FilePath "$here\out\build-docker.log"
$code = $LASTEXITCODE
Write-Host "== docker run exit code: $code"
Write-Host "== 日志：$here\out\build-docker.log"
if ($code -ne 0) { Write-Error "容器内构建失败（exit $code）；见上面的日志" }
