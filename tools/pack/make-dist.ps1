# make-dist.ps1 — 生成**发布布局**产物到 dist/，并打印 size/sha256（catalog.json 要用）。
#
#   dist/hicar7-recv@<ver>.tgz   tool kit（用 mgu-store 自带的 deploy/hu artifact 打包，需要 Windows 侧 node）
#   dist/hicar7_app@<ver>.tgz    OAP 源码包（build:"unit"：app 目录原样打包）
#
# 可重复：tar 用固定 mtime/所有者/排序，gzip 用 -n（不写时间戳与文件名），同样输入 → 同样 sha256。
#
# 用法： powershell -ExecutionPolicy Bypass -File tools\pack\make-dist.ps1
$ErrorActionPreference = 'Stop'

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$mguStore = Join-Path $root 'src\mgu-store'
$dist = if ($env:DIST) { $env:DIST } else { Join-Path $root 'dist' }
$recvDir = Join-Path $root 'native\hicar7-recv'
$appDir = Join-Path $root 'apps\hicar7_app'

$recvVer = (Get-Content (Join-Path $recvDir 'component.json') -Raw | ConvertFrom-Json).version
$appVer = (Get-Content (Join-Path $appDir 'mgu-app.json') -Raw | ConvertFrom-Json).version

New-Item -ItemType Directory -Force -Path $dist | Out-Null

$serviceBinary = Join-Path $recvDir 'build\hicar7-recv'
if (-not (Test-Path $serviceBinary)) {
    throw "缺少 $serviceBinary：先在 WSL 里跑 native/hicar7-recv/build-service-zig.sh"
}

# ── 身份文件：**不进仓库**，但**打进 tool 包**（上游模型：连接参数构建时打进安装包 ✓）
#    这样装机后它自动落在 /var/opt/hicar7-recv/openhc-identity.json（0600），车主不必手工 scp ✓。
#    来源：$env:HICAR7_IDENTITY，默认 ~/.config/hicar7/openhc-identity.json（从**公开的 OpenHC APK** 取出，
#    见 docs/runbook-mgu.md §2.2 —— 它本来就在公网上可下载，不是车主独有密钥）。
$identitySrc = if ($env:HICAR7_IDENTITY) { $env:HICAR7_IDENTITY } else { Join-Path $env:USERPROFILE '.config\hicar7\openhc-identity.json' }
if (-not (Test-Path $identitySrc)) {
    throw "缺少身份文件 $identitySrc —— 设 HICAR7_IDENTITY=<路径>（来源见 docs/runbook-mgu.md §2.2）；包里必须带它，否则装完服务起不来"
}
$identityStaged = Join-Path $recvDir 'openhc-identity.json'
if (Test-Path $identityStaged) { throw "组件目录里已经有 $identityStaged ✗ —— 它绝不该留在仓库里（先删掉）" }
Write-Host "==== 身份文件：$identitySrc → 打进 tool 包（openhc-identity.json，0600）"
Write-Host "     注意：**发布出去的包会含这份身份**（它取自公开 APK；仓库里仍然绝不放它）"

Write-Host "==== tool: hicar7-recv@$recvVer"
Copy-Item -Force $identitySrc $identityStaged
Push-Location $mguStore
try {
    node deploy/hu artifact $recvDir --out $dist | Out-Null
} finally {
    Pop-Location
    # 无论打包成功与否都要把暂存的身份文件清掉 ⇒ 仓库/组件目录里不留它 ✓
    if (Test-Path $identityStaged) { Remove-Item -Force $identityStaged }
}
if (Test-Path $identityStaged) { throw "暂存的身份文件没清掉：$identityStaged" }

Write-Host "==== app: hicar7_app@$appVer (source package, build:unit)"
$appTgz = Join-Path $dist "hicar7_app@$appVer.tgz"
if (Test-Path $appTgz) { Remove-Item $appTgz -Force }
function ConvertTo-WslPath([string]$windowsPath) {
    $full = [System.IO.Path]::GetFullPath($windowsPath)
    if ($full.Length -lt 3 -or $full[1] -ne ':') { throw "不是本机盘符路径: $windowsPath" }
    $drive = $full.Substring(0, 1).ToLower()
    $rest = $full.Substring(3).Replace('\', '/')
    return "/mnt/$drive/$rest"
}

$appDirWsl = ConvertTo-WslPath $appDir
$appTgzWsl = ConvertTo-WslPath $appTgz
wsl -d Ubuntu-22.04 -- bash -lc "tar --sort=name --mtime='@1767225600' --owner=0 --group=0 --numeric-owner -C '$appDirWsl' -cf - . | gzip -n -9 > '$appTgzWsl'"

Write-Host "==== 产物与校验值（catalog.json 用）"
# 把仓库根的 catalog.json 也放一份到产物目录：上游发布器（release/publish.js）对 `dir:<路径>` 目标的定义是
# "catalog.json、它指名的图标与产物**并排**" ⇒ 这样 dist/ 本身就是**可直接当源**的目录 ✓，
# 不需要发布时再手动把两个东西搬到一起（那正是容易漏的一步 ✗）。
$rootCatalog = Join-Path $root 'catalog.json'
if (Test-Path $rootCatalog) {
  Copy-Item -Force $rootCatalog (Join-Path $dist 'catalog.json')
  Write-Host "  已放入: dist/catalog.json（与产物并排 ⇒ dist/ 可直接当源用）"
} else {
  Write-Host "  注意: 仓库根没有 catalog.json，dist/ 不能直接当源用（先跑 validate-catalog 生成/校验它）"
}
Get-ChildItem $dist -Filter '*.tgz' | Sort-Object Name | ForEach-Object {
    $sha = (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower()
    "{0}`tsize={1}`tsha256={2}" -f $_.Name, $_.Length, $sha
}
