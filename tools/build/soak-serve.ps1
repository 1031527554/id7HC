# soak-serve.ps1 — 长时间运行回归：服务持续跑几分钟并周期性被查询，**采样 RSS 断言不增长**。
#
# 为什么要有它：这是个 root 常驻进程，泄漏不会立刻显现，装到车上才发现（而车上没人重启它）。
# 做法：起服务（tcp 端点、临时身份/信任库）→ 跑 soak-serve.js 持续查询 → 前后各采一次 VmRSS。
#
# 用法： powershell -ExecutionPolicy Bypass -File tools\build\soak-serve.ps1 [-Seconds 30]
param([int]$Seconds = 30, [switch]$Waiting)
# -Waiting：模拟"应用连着、手机始终不来"——服务用 --relisten 常驻，会话一直不结束；
# 断言绝不出现 ended、每次 status 都说 peer=false/phase=waiting，且 RSS 不涨。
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

# 合成身份（假值）
$identityPath = Join-Path $env:TEMP 'hicar7-soak-identity.json'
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

$trustPath = Join-Path $env:TEMP 'hicar7-soak-trust.bin'
if (Test-Path $trustPath) { Remove-Item $trustPath -Force }

$controlPort = 43481
$eventsPort = 43482
$control = "tcp:0.0.0.0:$controlPort"
$events = "tcp:0.0.0.0:$eventsPort"
# 客户端**连 127.0.0.1**：0.0.0.0 可以当绑定地址，但当目的地址不可靠（实测会被拒）
$clientControl = "tcp:127.0.0.1:$controlPort"
$clientEvents = "tcp:127.0.0.1:$eventsPort"
$log = Join-Path $env:TEMP 'hicar7-soak.log'
$pidFile = '/tmp/hicar7-soak.pid'
if (Test-Path $log) { Remove-Item $log -Force }

# `echo $$ > pid; exec bin ...`：exec 之后 PID 不变，采样才采得到那个进程
$relistenArg = if ($Waiting) { " --relisten" } else { "" }
$mode = if ($Waiting) { "waiting" } else { "status" }
$bash = "echo `$`$ > $pidFile; exec $(ConvertTo-WslPath $bin) --serve --identity $(ConvertTo-WslPath $identityPath) " +
        "--trust $(ConvertTo-WslPath $trustPath) --control $control --events $events --port 43302 $relistenArg"
Write-Host "==== 起服务（持续 $Seconds 秒）: $control / $events"
$proc = Start-Process -FilePath 'wsl' -ArgumentList "-d Ubuntu-22.04 -- bash -lc `"$bash`"" `
    -RedirectStandardOutput $log -RedirectStandardError "$log.err" -PassThru -NoNewWindow

function Get-ServiceRssKb {
    $out = wsl -d Ubuntu-22.04 -- bash -lc "cat $pidFile 2>/dev/null | xargs -r -I{} grep VmRSS /proc/{}/status 2>/dev/null"
    if ($out -match '(\d+)') { return [int]$Matches[1] }
    return -1
}

try {
    $ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        if ($proc.HasExited) { break }
        try {
            $c = New-Object System.Net.Sockets.TcpClient
            $c.Connect('127.0.0.1', $controlPort); $c.Close()
            $ready = $true; break
        } catch { Start-Sleep -Milliseconds 200 }
    }
    if (-not $ready) {
        Write-Host "---- 服务输出"; Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue
        Get-Content "$log.err" -Encoding UTF8 -ErrorAction SilentlyContinue
        throw "服务没有在 12 秒内监听 $controlPort"
    }

    $rssBefore = Get-ServiceRssKb
    Write-Host ("  起始 RSS: {0} kB" -f $rssBefore)

    $wslSoak = ConvertTo-WslPath (Join-Path $root 'tools\app\soak-serve.js')
$clientCmd = "~/.cache/hicar7-node/bin/node $wslSoak $clientControl $clientEvents $Seconds $mode"
$soakOut = wsl -d Ubuntu-22.04 -- bash -lc $clientCmd
$soakOut | ForEach-Object { Write-Host $_ }
# 注意：$soakOut 是**数组**，直接 -notmatch 会返回"不匹配的行"（非空即真）→ 误报。必须先 join 成字符串。
$soakText = $soakOut -join "`n"
if ($soakText -notmatch 'soak-serve: OK') { throw "soak 期间服务回复异常（见上面的输出）" }
    if ($LASTEXITCODE -ne 0) { throw "soak 期间服务回复异常（exit $LASTEXITCODE）" }

    $rssAfter = Get-ServiceRssKb
    Write-Host ("  结束 RSS: {0} kB" -f $rssAfter)
} finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 400
    Write-Host "==== 服务侧输出"
    Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue | Select-Object -Last 10
}

if ($rssBefore -le 0 -or $rssAfter -le 0) { throw "没能采到 RSS（pid=$pidFile）" }
$growth = $rssAfter - $rssBefore
Write-Host ("  RSS 增长: {0} kB（阈值 8192 kB）" -f $growth)
if ($growth -gt 8192) { throw "长时间运行 RSS 增长过大：$growth kB" }
Write-Host "==== soak-serve: OK（无泄漏迹象 + 全程可响应）"
