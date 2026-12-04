# smoke-serve.ps1 — 端到端验证**正式模式** `--serve`（离车侧能跑到哪一步就验到哪一步）。
#
# 造一份合成身份文件（假值，绝不使用真车数据）→ 用 tcp 端点起服务（WSL 里没有 node，
# 且 unix socket 跨不过 WSL/Windows 边界）→ 用应用侧真的 protocol.js 客户端驱动它：
# 期待 收到 ev=listening（编排器开了控制监听）→ status 报文 → stop 后 ev=ended。
#
# 用法： powershell -ExecutionPolicy Bypass -File tools\build\smoke-serve.ps1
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

# 合成身份（全是假值；结构与上游 docs/identity.example.json 一致）
$identityPath = Join-Path $env:TEMP 'hicar7-serve-identity.json'
$identity = @'
{
  "format": 1,
  "host": { "modelId": "000000", "subModelId": "00", "brand": "car", "deviceName": "OpenHC" },
  "nearbyKeys": {
    "rootKey": "AAAAAAAAAAAAAAAAAAAAAA==",
    "constA": "AAAAAAAAAAAAAAAAAAAAAA==",
    "constB": "AAAAAAAAAAAAAAAAAAAAAA=="
  },
  "authService": { "packageName": "example.package", "serviceType": "EXAMPLE", "envelopeVersion": "example" }
}
'@
[System.IO.File]::WriteAllText($identityPath, $identity, [System.Text.UTF8Encoding]::new($false))

$controlPort = 43281
$eventsPort = 43282
$control = "tcp:0.0.0.0:$controlPort"
$events = "tcp:0.0.0.0:$eventsPort"
# 客户端**连 127.0.0.1**：0.0.0.0 可以当绑定地址，但当目的地址不可靠（实测会被拒）
$clientControl = "tcp:127.0.0.1:$controlPort"
$clientEvents = "tcp:127.0.0.1:$eventsPort"
$log = Join-Path $env:TEMP 'hicar7-serve.log'
if (Test-Path $log) { Remove-Item $log -Force }

# 信任库：阶段 1 用不存在的文件（= 首次运行）；阶段 2 用损坏文件验证"报错而不清空"
$trustPath = Join-Path $env:TEMP 'hicar7-serve-trust.bin'
if (Test-Path $trustPath) { Remove-Item $trustPath -Force }

$bash = "$(ConvertTo-WslPath $bin) --serve --identity $(ConvertTo-WslPath $identityPath) " +
        "--trust $(ConvertTo-WslPath $trustPath) " +
        "--control $control --events $events --port 43301 --capture /tmp/hicar7-serve-capture.h264"
Write-Host "==== 起服务（WSL）：--serve --control $control"
$proc = Start-Process -FilePath 'wsl' -ArgumentList "-d Ubuntu-22.04 -- bash -lc `"$bash`"" `
    -RedirectStandardOutput $log -RedirectStandardError "$log.err" -PassThru -NoNewWindow

try {
    $ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        if ($proc.HasExited) { break }
        try {
            # 只探 control：探 events 会顶掉真应用的连接（服务只接受一条），
            # 而"后连上来也能查到监听端口"由 status.listeningPort 保证。
            $c = New-Object System.Net.Sockets.TcpClient
            $c.Connect('127.0.0.1', $controlPort); $c.Close()
            $ready = $true; break
        } catch { Start-Sleep -Milliseconds 200 }
    }
    if (-not $ready) {
        Write-Host "---- 服务输出"; Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue
        Get-Content "$log.err" -Encoding UTF8 -ErrorAction SilentlyContinue
        throw "服务没有在 12 秒内监听 $controlPort/$eventsPort"
    }

    Write-Host "==== 客户端（Windows node，跑应用侧 protocol.js）"
    $wslClient = ConvertTo-WslPath (Join-Path $root 'tools\app\interop-serve.js')
$clientCmd = "~/.cache/hicar7-node/bin/node $wslClient $clientControl $clientEvents"
# 客户端在 WSL 里跑（同侧通信稳定；Windows↔WSL 的 localhost 转发实测不可靠）
$clientOut = wsl -d Ubuntu-22.04 -- bash -lc $clientCmd
$clientOut | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) { throw "interop-serve 失败（exit $LASTEXITCODE）" }
} finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 400
    Write-Host "==== 服务侧输出"
    Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue | Select-Object -Last 12
}

# 阶段 1 的摘要必须**如实**报告还没有解码器（不假装出画面）
$summary = Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue | Out-String
if ($summary -notmatch 'decoder=absent') { throw "服务摘要里应如实报告 decoder=absent" }
Write-Host "  阶段 1 摘要如实报告 decoder=absent +（frames_written=0）✓"

# ── 阶段 2：损坏的信任库必须"启动失败且原样保留"，不能静默清空
Write-Host "==== 损坏信任库：应启动失败且不动文件"
$garbage = "not-a-trust-store"
[System.IO.File]::WriteAllText($trustPath, $garbage, [System.Text.UTF8Encoding]::new($false))
$badLog = Join-Path $env:TEMP 'hicar7-serve-badtrust.log'
$badProc = Start-Process -FilePath 'wsl' -ArgumentList "-d Ubuntu-22.04 -- bash -lc `"$bash`"" `
    -RedirectStandardOutput $badLog -RedirectStandardError "$badLog.err" -PassThru -NoNewWindow
$badProc.WaitForExit(15000) | Out-Null
if (-not $badProc.HasExited) { Stop-Process -Id $badProc.Id -Force; throw "损坏信任库时服务没有退出" }
$badOut = (Get-Content $badLog -Encoding UTF8 -ErrorAction SilentlyContinue) -join "`n"
$badErr = (Get-Content "$badLog.err" -Encoding UTF8 -ErrorAction SilentlyContinue) -join "`n"
$badText = "$badOut`n$badErr"
$exitOk = $badProc.ExitCode -ne 0
$messageOk = $badText -match '信任库打不开'
$fileOk = ([System.IO.File]::ReadAllText($trustPath)) -eq $garbage
Write-Host ("  退出码非 0: {0}；有明确原因: {1}；文件未被清空: {2}（exit={3}）" -f $exitOk, $messageOk, $fileOk, $badProc.ExitCode)
if (-not ($exitOk -and $messageOk -and $fileOk)) {
    Write-Host "---- 输出"; $badText
    throw "损坏信任库的处理不符合预期"
}
Write-Host "==== smoke-serve: OK（含损坏信任库语义）"
