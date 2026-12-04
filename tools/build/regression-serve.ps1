# regression-serve.ps1 — 服务端到端**回归基线**：固定脚本 + 计数器 JSON + 与基线逐字段比对。
#
# 为什么要有它：服务的行为（事件序列、各类计数）是它对外契约的一部分；一旦哪天悄悄变了，
# 车机上很难发现。这里把"同样的 8 条 op 会发生什么"固化成 tools/build/serve-baseline.json。
#
# 用法： powershell -ExecutionPolicy Bypass -File tools\build\regression-serve.ps1
$ErrorActionPreference = 'Stop'

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$bin = Join-Path $root 'native\hicar7-recv\build\hicar7-recv'
$baselinePath = Join-Path $PSScriptRoot 'serve-baseline.json'
if (-not (Test-Path $bin)) { throw "缺少 $bin：先跑 native/hicar7-recv/build-service-zig.sh" }
if (-not (Test-Path $baselinePath)) { throw "缺少基线 $baselinePath" }

function ConvertTo-WslPath([string]$windowsPath) {
    $full = [System.IO.Path]::GetFullPath($windowsPath)
    if ($full.Length -lt 3 -or $full[1] -ne ':') { throw "不是本机盘符路径: $windowsPath" }
    $drive = $full.Substring(0, 1).ToLower()
    $rest = $full.Substring(3).Replace('\', '/')
    return "/mnt/$drive/$rest"
}

$identityPath = Join-Path $env:TEMP 'hicar7-regr-identity.json'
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

$trustPath = Join-Path $env:TEMP 'hicar7-regr-trust.bin'
$summaryPath = Join-Path $env:TEMP 'hicar7-regr-summary.json'
foreach ($p in @($trustPath, $summaryPath)) { if (Test-Path $p) { Remove-Item $p -Force } }

$controlPort = 43581
$eventsPort = 43582
$control = "tcp:0.0.0.0:$controlPort"
$events = "tcp:0.0.0.0:$eventsPort"
# 客户端**连 127.0.0.1**：0.0.0.0 可以当绑定地址，但当目的地址不可靠（实测会被拒）
$clientControl = "tcp:127.0.0.1:$controlPort"
$clientEvents = "tcp:127.0.0.1:$eventsPort"
$log = Join-Path $env:TEMP 'hicar7-regr.log'
if (Test-Path $log) { Remove-Item $log -Force }

$bash = "$(ConvertTo-WslPath $bin) --serve --identity $(ConvertTo-WslPath $identityPath) " +
        "--trust $(ConvertTo-WslPath $trustPath) --control $control --events $events --port 43303 " +
        "--summary-json $(ConvertTo-WslPath $summaryPath)"
Write-Host "==== 起服务（回归脚本）"
$proc = Start-Process -FilePath 'wsl' -ArgumentList "-d Ubuntu-22.04 -- bash -lc `"$bash`"" `
    -RedirectStandardOutput $log -RedirectStandardError "$log.err" -PassThru -NoNewWindow

# 等日志出现 "serving on"——**不要用 socket 探活**：探活会顶掉应用的连接，把 listening 事件吃掉
$ready = $false
for ($i = 0; $i -lt 100; $i++) {
    if ($proc.HasExited) { break }
    $text = Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue | Out-String
    if ($text -match 'serving on') { $ready = $true; break }
    Start-Sleep -Milliseconds 200
}
if (-not $ready) {
    Write-Host "---- 服务输出"; Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue
    throw "服务没有在 20 秒内进入 serving"
}

Write-Host "  客户端端点: [$clientControl] [$clientEvents]"
# 客户端**在 WSL 里跑**：服务在 WSL 内，而 Windows↔WSL 的 localhost 转发在本机不可靠
# （实测时通时不通）。同侧通信才是稳定的，车机上本来也是同侧（unix socket）。
$wslScript = ConvertTo-WslPath (Join-Path $root 'tools\app\scenario-serve.js')
$clientCmd = "~/.cache/hicar7-node/bin/node $wslScript $clientControl $clientEvents"
$scenarioText = (wsl -d Ubuntu-22.04 -- bash -lc $clientCmd | Select-Object -Last 1)
$scenarioExit = $LASTEXITCODE
Write-Host "  场景输出: $scenarioText"

$proc.WaitForExit(15000) | Out-Null
if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force; throw "服务在 stop 之后没有自行退出" }
Write-Host "==== 服务侧输出"
Get-Content $log -Encoding UTF8 -ErrorAction SilentlyContinue | Select-Object -Last 12

if ($scenarioExit -ne 0) { throw "场景脚本失败（exit $scenarioExit）" }
if (-not (Test-Path $summaryPath)) { throw "服务没有写出摘要 JSON（--summary-json）" }

$actual = Get-Content $summaryPath -Raw | ConvertFrom-Json
$baseline = Get-Content $baselinePath -Raw | ConvertFrom-Json
$scenario = $scenarioText | ConvertFrom-Json

$problems = New-Object System.Collections.Generic.List[string]

# 1) 事件序列必须完全一致
$expectedEvents = ($baseline.events -join ',')
$actualEvents = ($scenario.events -join ',')
if ($expectedEvents -ne $actualEvents) {
    $problems.Add("事件序列不一致：期望 [$expectedEvents]，实际 [$actualEvents]")
}
if ($scenario.malformed -ne 0) { $problems.Add("应用侧解出了坏 JSON：$($scenario.malformed)") }
if ($scenario.sent -ne $baseline.summary.ops) {
    $problems.Add("发出的 op 数不一致：期望 $($baseline.summary.ops)，实际 $($scenario.sent)")
}

# 2) 计数器逐字段比对（只比基线里列出的字段；多出来的字段会提示）
foreach ($field in $baseline.summary.PSObject.Properties) {
    $name = $field.Name
    $expected = $field.Value
    $actualValue = $actual.$name
    if ($null -eq $actualValue) {
        $problems.Add("摘要缺字段：$name")
        continue
    }
    if ("$actualValue" -ne "$expected") {
        $problems.Add("字段 $name 不一致：期望 $expected，实际 $actualValue")
    }
}
foreach ($field in $actual.PSObject.Properties) {
    if ($null -eq $baseline.summary.$($field.Name)) {
        Write-Host "  （提示）摘要多出新字段：$($field.Name)=$($field.Value)"
    }
}

Write-Host "==== 比对结果"
if ($problems.Count -gt 0) {
    foreach ($p in $problems) { Write-Host "FAIL $p" }
    throw "与基线不一致（$($problems.Count) 处）"
}
Write-Host "  事件序列: [$actualEvents]"
Write-Host "  计数器: ops=$($actual.ops) input_fwd=$($actual.input_forwarded) input_drop=$($actual.input_dropped) frame_ops=$($actual.frame_ops) events_sent=$($actual.events_sent) decoder=$($actual.decoder)"
Write-Host "==== regression-serve: OK（与 tools/build/serve-baseline.json 完全一致）"
