# interop-applink.ps1 — 跨语言验证应用↔服务契约（docs/app-shell.md §3）。
#
# 为什么不由 .sh 驱动：WSL 里没有 node（车机上是 Node 8，开发机上 node 只在 Windows）。
# unix socket 跨不过 WSL/Windows 边界，所以服务用 `tcp:` 端点（AppLink 支持的开发/测试形式），
# Windows 侧用**应用真的 protocol.js 客户端**连过去（WSL2 的 localhost 转发）。
#
# 用法： powershell -ExecutionPolicy Bypass -File tools\app\interop-applink.ps1
$ErrorActionPreference = 'Stop'

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$bin = Join-Path $root 'native\hicar7-recv\build\hicar7-recv'
if (-not (Test-Path $bin)) { throw "缺少 $bin：先跑 native/hicar7-recv/build-service-zig.sh" }

function ConvertTo-WslPath([string]$windowsPath) {
    $full = [System.IO.Path]::GetFullPath($windowsPath)
    if ($full.Length -lt 3 -or $full[1] -ne ':') { throw "不是本机盘符路径: $windowsPath" }
    $drive = $full.Substring(0, 1).ToLower()
    $rest = $full.Substring(3).Replace('\', '/')
    return "/mnt/$drive/$rest"
}
$binWsl = ConvertTo-WslPath $bin

$controlPort = 43181
$eventsPort = 43182
$control = "tcp:0.0.0.0:$controlPort"
$events = "tcp:0.0.0.0:$eventsPort"
# 客户端**连 127.0.0.1**：0.0.0.0 可以当绑定地址，但当目的地址不可靠（实测会被拒）
$clientControl = "tcp:127.0.0.1:$controlPort"
$clientEvents = "tcp:127.0.0.1:$eventsPort"
$log = Join-Path $env:TEMP 'hicar7-interop-service.log'
if (Test-Path $log) { Remove-Item $log -Force }

Write-Host "==== 起服务（WSL）：$control / $events"
$bash = "$binWsl --smoke-applink $control $events 40"
$proc = Start-Process -FilePath 'wsl' `
    -ArgumentList "-d Ubuntu-22.04 -- bash -lc `"$bash`"" `
    -RedirectStandardOutput $log -RedirectStandardError "$log.err" -PassThru -NoNewWindow

try {
    $ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        if ($proc.HasExited) { break }
        try {
            $c = New-Object System.Net.Sockets.TcpClient
            $c.Connect('127.0.0.1', $controlPort); $c.Close()
            $e = New-Object System.Net.Sockets.TcpClient
            $e.Connect('127.0.0.1', $eventsPort); $e.Close()
            $ready = $true; break
        } catch { Start-Sleep -Milliseconds 200 }
    }
    if (-not $ready) {
        Write-Host "---- 服务输出"; Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue
        Get-Content "$log.err" -Encoding UTF8 -ErrorAction SilentlyContinue
        throw "服务没有在 12 秒内监听 $controlPort/$eventsPort"
    }

    Write-Host "==== 客户端（Windows node，跑应用侧 protocol.js）"
    $wslIx = ConvertTo-WslPath (Join-Path $root 'tools\app\interop-applink.js')
$clientCmd = "~/.cache/hicar7-node/bin/node $wslIx $clientControl $clientEvents"
$clientOut = wsl -d Ubuntu-22.04 -- bash -lc $clientCmd
$clientOut | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) { throw "interop 失败（exit $LASTEXITCODE）" }
} finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 300
    Write-Host "==== 服务侧输出"
    Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue | Select-Object -Last 6
}
