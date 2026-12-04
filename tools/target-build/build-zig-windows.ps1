# build-zig-windows.ps1 — 路径 (a')：**不需要 WSL** 的 Windows 原生 Zig 交叉编译
#
# 与 build-zig.sh 用同一份源码、同一个目标三元组 x86_64-linux-gnu.2.27。
# 落地位置：$env:LOCALAPPDATA\hicar7-zig（不进仓库、不需要管理员权限、不改 PATH）。
# 用法：powershell -ExecutionPolicy Bypass -File build-zig-windows.ps1
param(
    [string]$ZigRoot = "$env:LOCALAPPDATA\hicar7-zig",
    # 复现性：锁定版本；传 "latest" 跟随最新稳定版
    [string]$ZigVersion = "0.17.1"
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { New-Item -ItemType Directory -Path $out | Out-Null }
if (-not (Test-Path $ZigRoot)) { New-Item -ItemType Directory -Path $ZigRoot | Out-Null }

# 1) 解析最新稳定版 zig 的 Windows 包
$index = Join-Path $ZigRoot "index.json"
if (-not (Test-Path $index)) {
    Write-Host "== 下载 index.json"
    Invoke-WebRequest -Uri "https://ziglang.org/download/index.json" -OutFile $index -UseBasicParsing
}
$meta = Get-Content $index -Raw | ConvertFrom-Json
$stable = ($meta.PSObject.Properties.Name | Where-Object { $_ -ne "master" } |
    Sort-Object { [version]$_ })[-1]
if ($ZigVersion -and $ZigVersion -ne "latest") {
    if (-not $meta.PSObject.Properties.Name.Contains($ZigVersion)) {
        throw "index.json 里没有版本 $ZigVersion（最新稳定版：$stable）"
    }
    $stable = $ZigVersion
}
$entry = $meta.$stable.'x86_64-windows'
Write-Host "== zig $stable (x86_64-windows): $($entry.tarball)"

# 2) 下载 + 校验 sha256 + 解压（只做一次）
$zigExe = Get-ChildItem -Path $ZigRoot -Recurse -Filter zig.exe -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $zigExe) {
    $zip = Join-Path $ZigRoot "zig.zip"
    Write-Host "== 下载并解压 zig"
    Invoke-WebRequest -Uri $entry.tarball -OutFile $zip -UseBasicParsing
    $sha = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
    if ($sha -ne $entry.shasum.ToLower()) { throw "sha256 不匹配: $sha != $($entry.shasum)" }
    Write-Host "== sha256 OK: $sha"
    Expand-Archive -Path $zip -DestinationPath $ZigRoot -Force
    Remove-Item $zip
    $zigExe = Get-ChildItem -Path $ZigRoot -Recurse -Filter zig.exe | Select-Object -First 1
}
if (-not $zigExe) { throw "解压后没找到 zig.exe" }
Write-Host "== zig: $($zigExe.FullName)"
& $zigExe.FullName version

# 3) 交叉编译到 x86_64-linux-gnu.2.27
$src = Join-Path $here "src\target_probe.cpp"
$bin = Join-Path $out "hicar7-probe-zigwin-glibc227"
$binStrip = Join-Path $out "hicar7-probe-zigwin-glibc227-strip"
$common = @("-std=c++17", "-O2", "-Wall", "-Wextra", "-pthread")

Write-Host "== 编译（带 debug_info，体积对照）"
& $zigExe.FullName c++ -target x86_64-linux-gnu.2.27 @common $src -o $bin
if ($LASTEXITCODE -ne 0) { throw "zig 编译失败" }

Write-Host "== 编译（链接时 strip，交付形态）"
& $zigExe.FullName c++ -target x86_64-linux-gnu.2.27 @common "-Wl,-s" $src -o $binStrip
if ($LASTEXITCODE -ne 0) { throw "zig strip 编译失败" }

Get-Item $bin, $binStrip | Select-Object Name, Length | Format-Table -AutoSize

# 4) 校验：优先用 WSL 的 readelf（没有 WSL 就只报体积，并提示用 verify-elf.sh 时再验）
$wsl = Get-Command wsl -ErrorAction SilentlyContinue
if ($wsl) {
    $wslHere = "/mnt/c" + ($here.Substring(2) -replace '\\', '/')
    $wslBin = "/mnt/c" + ($binStrip.Substring(2) -replace '\\', '/')
    Write-Host "== 用 WSL 校验：$wslBin"
    wsl -d Ubuntu-22.04 -- bash -lc "sh '$wslHere/verify-elf.sh' '$wslBin'"
} else {
    Write-Host "== 没有 WSL：跳过 readelf 校验（在有 readelf 的机器上运行 verify-elf.sh $binStrip 即可）"
}
