#Requires -Version 7
<#
.SYNOPSIS
  三方资源对比实测：官方 Lite、基座 Lite、当前候选，同一会话内交替顺序、同配置同采样协议。
.DESCRIPTION
  每轮依次运行三个版本（奇数轮 official -> candidate -> base，偶数轮反向），
  每版本：隔离运行目录 -> 启动 -> 稳定 8 秒 -> 几何快照 -> Measure-Process（预热 + 采样）-> 快照 -> 退出。
  结果写入 -OutRoot，供 Summarize-Baseline.ps1 汇总。
#>
param(
    [int]$Rounds = 3,
    [int]$WarmupSec = 30,
    [int]$DurationSec = 120,
    [string]$OutRoot = "artifacts\\baseline-runs\\candidate-$(Get-Date -Format 'yyyyMMdd-HHmmss')",
    [string]$OfficialExe = 'artifacts\\baseline-official\\Bin\\x64\\Release (lite)\\TrafficMonitor.exe',
    [string]$BaseExe = 'artifacts\\baseline-base\\Bin\\x64\\Release (lite)\\TrafficMonitor.exe',
    [string]$CandidateExe = 'Bin\\x64\\Release (lite)\\TrafficMonitor.exe',
    [string]$ConfigFile = 'tests\\qa\\baseline-config.ini',
    [string]$Note = '',
    [switch]$InteractiveHover
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
$repo = (Get-Location).Path
$OutRoot = [IO.Path]::GetFullPath($OutRoot)
New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null
$official = (Resolve-Path -LiteralPath $OfficialExe).Path
$base = (Resolve-Path -LiteralPath $BaseExe).Path
$candidate = (Resolve-Path -LiteralPath $CandidateExe).Path

function Get-EnvInfo {
    param([string]$Label)
    $fg = Get-Process | Where-Object { $_.MainWindowHandle -ne 0 -and $_.MainWindowTitle -ne '' } | Select-Object -First 40 |
        ForEach-Object { [ordered]@{ name = $_.ProcessName; pid = $_.Id } }
    $batt = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue | Select-Object -First 1
    $scheme = (powercfg /getactivescheme 2>$null) -join ' '
    $screens = @([System.Windows.Forms.Screen]::AllScreens | ForEach-Object { "$($_.DeviceName) $($_.Bounds.Width)x$($_.Bounds.Height)@$($_.Bounds.X),$($_.Bounds.Y) primary=$($_.Primary)" })
    [ordered]@{
        label = $Label
        time = (Get-Date).ToString('o')
        machine = $env:COMPUTERNAME
        os = (Get-CimInstance Win32_OperatingSystem).Caption + ' ' + (Get-CimInstance Win32_OperatingSystem).Version
        osBuild = (Get-CimInstance Win32_OperatingSystem).BuildNumber
        powerOnline = if ($batt) { [int]$batt.BatteryStatus -in 2, 3, 6, 7, 8, 9 } else { $null }
        batteryStatus = if ($batt) { $batt.BatteryStatus } else { $null }
        batteryPct = if ($batt) { $batt.EstimatedChargeRemaining } else { $null }
        powerScheme = $scheme
        foreground = @($fg | Where-Object { $_.name -notmatch 'pwsh|powershell|WindowsTerminal|explorer' })
        screens = $screens
        otherApps = @(Get-Process | Where-Object { $_.ProcessName -match 'TranslucentTB|wallpaper|Rainmeter|chrome|msedge|TrafficMonitor|PromptLibrary' } | Select-Object ProcessName, Id | ForEach-Object { "$($_.ProcessName)#$($_.Id)" })
    }
}

$officialHash = (Get-FileHash -LiteralPath $official -Algorithm SHA256).Hash
$baseHash = (Get-FileHash -LiteralPath $base -Algorithm SHA256).Hash
$candidateHash = (Get-FileHash -LiteralPath $candidate -Algorithm SHA256).Hash
if ($officialHash -ne '193DAEC9C35716EF44B799D1D1ABA2C9A24A8F0BB21387DCF1AA24FC19FACDF2') { Write-Warning "官方 exe 哈希与计划不符: $officialHash" }
if ($baseHash -ne '530B6E8F145AE28D36340BABB373A8702F0DCC6D6D02B26E1825BE4F0F0687B7') { Write-Warning "基座 exe 哈希与计划不符: $baseHash" }
if ($candidateHash -eq $officialHash -or $candidateHash -eq $baseHash) { throw '候选 exe 与基线哈希相同，无法判定为独立候选' }
$candidateCommit = (git -C $repo rev-parse HEAD).Trim()
$candidateDirty = @(git -C $repo status --porcelain)

$plan = @()
for ($r = 1; $r -le $Rounds; $r++) {
    $seq = if ($r % 2 -eq 1) { @('official','candidate','base') } else { @('base','candidate','official') }
    foreach ($v in $seq) { $plan += [pscustomobject]@{ round = $r; version = $v } }
}
$manifest = [ordered]@{
    startedAt = (Get-Date).ToString('o')
    kind = 'candidate-comparison'
    note = $Note
    interactiveHover = [bool]$InteractiveHover
    hoverProtocol = if ($InteractiveHover) { 'tests/qa/Invoke-TaskbarHover.ps1：每版本采样预热+采样全程真实光标在任务栏窗口内匀速往返悬停（无点击、不切前台），参数 Seconds=Warmup+Duration+8、IntervalMs=40、PeriodMs=1500' } else { $null }
    rounds = $Rounds
    warmupSec = $WarmupSec
    durationSec = $DurationSec
    configFile = (Resolve-Path -LiteralPath $ConfigFile).Path
    configSha256 = (Get-FileHash -LiteralPath $ConfigFile -Algorithm SHA256).Hash
    exes = @(
        [ordered]@{ version = 'official'; path = $official; sha256 = $officialHash; gitCommit = '930f17533d6098989ebad62f210aa97d75ef174b' },
        [ordered]@{ version = 'base'; path = $base; sha256 = $baseHash; gitCommit = 'fd222be1b63d4279bcffb0115132cc8d11dfa9bc' },
        [ordered]@{ version = 'candidate'; path = $candidate; sha256 = $candidateHash; gitCommit = $candidateCommit; dirty = ($candidateDirty.Count -gt 0) }
    )
    order = @($plan)
    outRoot = $OutRoot
}
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $OutRoot 'manifest.json') -Encoding utf8
if (Get-Process -Name TrafficMonitor -ErrorAction SilentlyContinue) {throw "已有同名实例，未启动对照采样。"}
$results = @()
$idx = 0
foreach ($step in $plan) {
    $idx++
    $v = $step.version
    $exe = switch ($v) { 'official' { $official } 'base' { $base } default { $candidate } }
    $runDir = Join-Path $OutRoot ("{0:d2}-{1}-r{2}" -f $idx, $v, $step.round)
    Write-Output "[$(Get-Date -Format 'HH:mm:ss')] START $v round $($step.round) -> $runDir"
    $before = Get-EnvInfo -Label "$v-r$($step.round)-before"
    & pwsh -NoProfile -File (Join-Path $repo 'tests\\qa\\New-BaselineRunDir.ps1') -SourceExe $exe -RunDir $runDir -ConfigFile $ConfigFile -Force | Out-Null
    $proc = Start-Process -FilePath (Join-Path $runDir 'TrafficMonitor.exe') -WorkingDirectory $runDir -WindowStyle Hidden -PassThru
    Start-Sleep -Seconds 8
    if ($proc.HasExited) { throw "被测实例提前退出，停止采样" }
    & pwsh -NoProfile -File (Join-Path $repo 'tests\\qa\\Get-TaskbarSnapshot.ps1') -OutJson (Join-Path $runDir 'snapshot-before.json') | Out-Null
    $hoverInfo = $null
    $hoverProc = $null
    $hoverLog = $null
    if ($InteractiveHover) {
        $hoverLog = Join-Path $runDir 'hover.log'
        $hoverScript = Join-Path $repo 'tests\\qa\\Invoke-TaskbarHover.ps1'
        $hoverProc = Start-Process -FilePath (Join-Path $PSHOME 'pwsh.exe') -ArgumentList @('-NoProfile','-File',$hoverScript,'-Seconds',($WarmupSec+$DurationSec+8),'-OutLog',$hoverLog) -PassThru -WindowStyle Hidden
        Start-Sleep -Milliseconds 800
    }
    $measureStart = Get-Date
    & pwsh -NoProfile -File (Join-Path $repo 'tests\\qa\\Measure-Process.ps1') -OutCsv (Join-Path $runDir 'samples.csv') -OutSummaryJson (Join-Path $runDir 'summary.json') -ProcessName TrafficMonitor -WarmupSec $WarmupSec -DurationSec $DurationSec -IntervalMs 1000 -Note "$v round $($step.round); $Note" | Out-Null
    if ($hoverProc) {
        if (-not $hoverProc.WaitForExit(12000)) { try { $hoverProc.Kill() } catch {} }
        $hoverInfo = [ordered]@{ enabled = $true; log = $hoverLog; exited = $hoverProc.HasExited; exitCode = if ($hoverProc.HasExited) { $hoverProc.ExitCode } else { $null } }
        $hoverProc = $null
    }
    $running = @(Get-Process -Name TrafficMonitor -ErrorAction SilentlyContinue)
    & pwsh -NoProfile -File (Join-Path $repo 'tests\\qa\\Get-TaskbarSnapshot.ps1') -OutJson (Join-Path $runDir 'snapshot-after.json') | Out-Null
    $after = Get-EnvInfo -Label "$v-r$($step.round)-after"
    $aliveBeforeStop = $running.Count
    $pids = @($running | ForEach-Object { $_.Id })
    if (!$proc.HasExited) { $proc.Kill(); [void]$proc.WaitForExit(5000) }
    Start-Sleep -Milliseconds 1500
    $remaining = @(Get-Process -Name TrafficMonitor -ErrorAction SilentlyContinue).Count
    $summary = Get-Content -LiteralPath (Join-Path $runDir 'summary.json') -Raw | ConvertFrom-Json
    $runMeta = [ordered]@{
        index = $idx; round = $step.round; version = $v
        exe = $exe; exeSha256 = switch ($v) { 'official' { $officialHash } 'base' { $baseHash } default { $candidateHash } }
        runDir = $runDir; pids = $pids; aliveBeforeStop = $aliveBeforeStop; remainingAfterStop = $remaining
        measureStartedAt = $measureStart.ToString('o'); finishedAt = (Get-Date).ToString('o')
        envBefore = $before; envAfter = $after
        hover = $hoverInfo
        summary = $summary
    }
    $runMeta | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $runDir 'run.json') -Encoding utf8
    $results += $runMeta
    $res = ($summary.perProcess | Measure-Object).Count
    $medCpu = if ($res -gt 0) { ($summary.perProcess | ForEach-Object { $_.cpuPctMachine.median } | Measure-Object -Average).Average } else { $null }
    Write-Output "[$(Get-Date -Format 'HH:mm:ss')] DONE $v round $($step.round): pids=$($pids -join ',') alive=$aliveBeforeStop remain=$remaining cpuMedAvg=$medCpu"
    Start-Sleep -Seconds 4
}
$final = [ordered]@{
    finishedAt = (Get-Date).ToString('o')
    runs = @($results | ForEach-Object { [ordered]@{ index = $_.index; round = $_.round; version = $_.version; runDir = $_.runDir; exeSha256 = $_.exeSha256 } })
}
$final | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $OutRoot 'finished.json') -Encoding utf8
Write-Output "[$(Get-Date -Format 'HH:mm:ss')] ALL DONE -> $OutRoot"
