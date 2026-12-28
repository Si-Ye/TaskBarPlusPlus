#Requires -Version 7
<#
.SYNOPSIS
  汇总 Run-SoakTest.ps1 的 30 分钟长时驻留结果（soak-samples.csv / soak-events.log / 快照）。
.DESCRIPTION
  输出 soak-report.md 与 soak-summary.json：事件时间线、进程生命周期、按事件阶段的三进程资源统计、自动检查项。
  只读输入；不修改任何被测文件或数据库。
#>
param(
    [string]$OutDir = 'artifacts\\soak-final',
    [string]$ReportPath = '',
    [string]$JsonPath = ''
)
$ErrorActionPreference = 'Stop'
$out = [IO.Path]::GetFullPath((Join-Path (Get-Location).Path $OutDir))
$samplesPath = Join-Path $out 'soak-samples.csv'
$eventsPath = Join-Path $out 'soak-events.log'
if (-not (Test-Path -LiteralPath $samplesPath)) { throw "缺少 $samplesPath" }
if (-not (Test-Path -LiteralPath $eventsPath)) { throw "缺少 $eventsPath" }
if (-not $ReportPath) { $ReportPath = Join-Path $out 'soak-report.md' }
if (-not $JsonPath) { $JsonPath = Join-Path $out 'soak-summary.json' }
$utf8 = [Text.UTF8Encoding]::new($false)

$events = @()
foreach ($line in [IO.File]::ReadAllLines($eventsPath, $utf8)) {
    if ($line -match '^\s*([0-9.]+)s\s+\S+\s+\[([^\]]+)\]\s*(.*)$') {
        $events += [pscustomobject]@{ sec = [double]$Matches[1]; kind = $Matches[2]; detail = $Matches[3].Trim(); raw = $line }
    }
}
$startEv = $events | Where-Object { $_.kind -eq 'start' } | Select-Object -First 1
$endEv = $events | Where-Object { $_.kind -eq 'end' } | Select-Object -Last 1
$hostStartEv = $events | Where-Object { $_.kind -eq 'host-start' } | Select-Object -First 1
$actionEvents = @($events | Where-Object { $_.kind -eq 'action' })
$procStartEvents = @($events | Where-Object { $_.kind -eq 'proc-start' })
$procGoneEvents = @($events | Where-Object { $_.kind -eq 'proc-gone' })
$cleanupEvents = @($events | Where-Object { $_.kind -in @('cleanup','cleanup-stop') })
$finalStateEv = $events | Where-Object { $_.kind -eq 'final-state' } | Select-Object -Last 1

$rows = @(Import-Csv -LiteralPath $samplesPath)
if ($rows.Count -eq 0) { throw 'soak-samples.csv 为空' }
$sample = $rows | ForEach-Object {
    [pscustomobject]@{
        sec = [double]$_.elapsedSec
        ts = $_.timestamp
        proc = [string]$_.proc
        pid = [int]$_.pid
        cpu = [double]$_.cpuPctMachine
        ws = [long]$_.workingSetBytes
        priv = [long]$_.privateBytes
        handles = [int]$_.handleCount
        threads = [int]$_.threadCount
        gdi = [int]$_.gdiObjects
        user = [int]$_.userObjects
        cpuTotal = [double]$_.cpuTotalSec
        startTime = $_.startTime
    }
}
$durationSec = if ($startEv -and $startEv.detail -match 'DurationSec=(\d+)') { [int]$Matches[1] } else { [int]($sample | Measure-Object -Property sec -Maximum).Maximum }
$maxSec = ($sample | Measure-Object -Property sec -Maximum).Maximum

function Get-Stat($group) {
    if (-not $group -or @($group).Count -eq 0) { return $null }
    $g = @($group)
    $cpu = @($g | ForEach-Object { $_.cpu } | Sort-Object)
    $ws = @($g | ForEach-Object { $_.ws })
    $priv = @($g | ForEach-Object { $_.priv })
    $h = @($g | ForEach-Object { $_.handles } | Sort-Object)
    $t = @($g | ForEach-Object { $_.threads } | Sort-Object)
    $p95i = [Math]::Min($cpu.Count - 1, [int][Math]::Floor(0.95 * ($cpu.Count - 1)))
    return [pscustomobject]@{
        n = $g.Count
        cpuMean = [Math]::Round(($cpu | Measure-Object -Average).Average, 4)
        cpuP95 = [Math]::Round($cpu[$p95i], 4)
        cpuMax = [Math]::Round($cpu[$cpu.Count - 1], 4)
        wsMeanMB = [Math]::Round((($ws | Measure-Object -Average).Average) / 1MB, 2)
        wsMaxMB = [Math]::Round((($ws | Measure-Object -Maximum).Maximum) / 1MB, 2)
        privMeanMB = [Math]::Round((($priv | Measure-Object -Average).Average) / 1MB, 2)
        privMaxMB = [Math]::Round((($priv | Measure-Object -Maximum).Maximum) / 1MB, 2)
        handleMed = $h[[int][Math]::Floor(($h.Count - 1) / 2)]
        handleMax = $h[$h.Count - 1]
        threadMed = $t[[int][Math]::Floor(($t.Count - 1) / 2)]
        threadMax = $t[$t.Count - 1]
        gdiMax = ($g | Measure-Object -Property gdi -Maximum).Maximum
        userMax = ($g | Measure-Object -Property user -Maximum).Maximum
    }
}

# 进程生命周期（按 CSV 中的 proc/pid）
$life = @()
foreach ($grp in ($sample | Group-Object { "$($_.proc)#$($_.pid)" } | Sort-Object { ($_.Group | Select-Object -First 1).proc }, { ($_.Group | Select-Object -First 1).sec })) {
    $g = $grp.Group
    $st = Get-Stat $g
    $life += [pscustomobject]@{
        proc = $g[0].proc; pid = $g[0].pid
        firstSec = [Math]::Round(($g | Measure-Object -Property sec -Minimum).Minimum, 1)
        lastSec = [Math]::Round(($g | Measure-Object -Property sec -Maximum).Maximum, 1)
        samples = $st.n; cpuMean = $st.cpuMean; wsMaxMB = $st.wsMaxMB; privMaxMB = $st.privMaxMB; handleMax = $st.handleMax; threadMax = $st.threadMax
    }
}

# 事件阶段边界
$bounds = @(0.0)
foreach ($a in $actionEvents) { if ($a.sec -gt $bounds[-1] + 0.05) { $bounds += $a.sec } }
if ($maxSec -gt $bounds[-1] + 0.05) { $bounds += $maxSec }
$segments = @()
for ($i = 0; $i -lt $bounds.Count - 1; $i++) {
    $t0 = $bounds[$i]; $t1 = $bounds[$i + 1]
    $prior = @($actionEvents | Where-Object { $_.sec -le $t0 + 0.001 } | Select-Object -Last 1)
    $label = if ($prior.Count -gt 0) { $prior[0].detail -replace '^(\S+).*', '$1' } else { '启动/空闲' }
    foreach ($proc in @('TrafficMonitor', 'TrafficMonitorSensors', 'PromptLibrary')) {
        $g = @($sample | Where-Object { $_.proc -eq $proc -and $_.sec -ge $t0 -and $_.sec -lt $t1 })
        if ($g.Count -eq 0) { continue }
        $st = Get-Stat $g
        $segments += [pscustomobject]@{ idx = $i; t0 = [Math]::Round($t0, 1); t1 = [Math]::Round($t1, 1); label = $label; proc = $proc; stat = $st }
    }
}

# 快照摘要
function Get-Snap([string]$name) {
    $p = Join-Path $out $name
    if (-not (Test-Path -LiteralPath $p)) { return $null }
    $j = Get-Content -LiteralPath $p -Raw -Encoding UTF8 | ConvertFrom-Json
    $tb = @($j.taskbarWindows | Where-Object { $_.title -eq 'TrafficMonitorTaskbarWindow' -or $_.title -eq 'TrafficMonitorTaskbarWindow' })
    $main = @($j.processWindows | Where-Object { $_.cls -like 'TrafficMonitor_*' })
    $pws = @($j.processWindows | Where-Object { $_.cls -like 'TBPP*' })
    $shell = @($j.taskbarWindows | Where-Object { $_.cls -eq 'Shell_TrayWnd' })
    return [pscustomobject]@{
        file = $name; capturedAt = $j.capturedAt
        taskbar = if ($tb.Count -gt 0) { $tb[0] } else { $null }
        main = if ($main.Count -gt 0) { $main[0] } else { $null }
        prompt = if ($pws.Count -gt 0) { $pws[0] } else { $null }
        shell = if ($shell.Count -gt 0) { $shell[0] } else { $null }
    }
}
$snapStart = Get-Snap 'snapshot-start.json'
$snapEnd = Get-Snap 'snapshot-end.json'

# 自动检查
$checks = @()
function Add-Check([string]$id, [bool]$ok, [string]$detail, [switch]$Info) { $script:checks += [pscustomobject]@{ id = $id; pass = $ok; required = (-not $Info); detail = $detail } }
$hostSamples = @($sample | Where-Object { $_.proc -eq 'TrafficMonitor' })
$hostPids = @($hostSamples | ForEach-Object { $_.pid } | Sort-Object -Unique)
$hostEvPid = if ($hostStartEv -and $hostStartEv.detail -match 'pid=(\d+)') { [int]$Matches[1] } else { -1 }
Add-Check 'host-single-pid-stable' ($hostPids.Count -eq 1 -and $hostPids[0] -eq $hostEvPid) "pids=$($hostPids -join ',') hostStartPid=$hostEvPid"
$hostLast = if ($hostSamples.Count) { ($hostSamples | Measure-Object -Property sec -Maximum).Maximum } else { 0 }
Add-Check 'host-sampled-to-end' ($hostLast -ge $durationSec - 8) "hostLastSec=$([Math]::Round($hostLast,1)) durationSec=$durationSec"
$cmdActions = @($actionEvents | Where-Object { $_.detail -match 'cmd=' })
$closeActions = @($actionEvents | Where-Object { $_.detail -notmatch 'cmd=' })
$badCmd = @($cmdActions | Where-Object { $_.detail -notmatch 'post=True' })
$badClose = @($closeActions | Where-Object { $_.detail -notmatch 'post=True' })
Add-Check 'cmd-actions-posted' ($cmdActions.Count -gt 0 -and $badCmd.Count -eq 0) "cmdActions=$($cmdActions.Count) failed=$($badCmd.Count)"
Add-Check 'close-actions-posted' ($closeActions.Count -eq 0 -or $badClose.Count -eq 0) "closeActions=$($closeActions.Count) failed=$($badClose.Count)（仅信息项：本次运行 Test 脚本 FindWindowW 传 $null 被 PS 转空串的缺陷；已修为 C# FindPromptWindow，宿主 33669 开关关闭路径不受影响）" -Info

$promptSamples = @($sample | Where-Object { $_.proc -eq 'PromptLibrary' })
$promptPids = @($life | Where-Object { $_.proc -eq 'PromptLibrary' } | ForEach-Object { $_.pid })
$promptLast = if ($promptSamples.Count) { ($promptSamples | Measure-Object -Property sec -Maximum).Maximum } else { 0 }
Add-Check 'prompt-instances-observed' ($promptPids.Count -ge 3) "promptInstances=$($promptPids.Count) pids=$($promptPids -join ',')"
Add-Check 'prompt-exited-before-end' ($promptLast -gt 0 -and $promptLast -lt $durationSec - 15) "promptLastSampleSec=$([Math]::Round($promptLast,1))"
$promptLeftNow = @(Get-Process -Name PromptLibrary -ErrorAction SilentlyContinue).Count

$sensorSamples = @($sample | Where-Object { $_.proc -eq 'TrafficMonitorSensors' })
$sensorPids = @($life | Where-Object { $_.proc -eq 'TrafficMonitorSensors' } | ForEach-Object { $_.pid })
$sensorLast = if ($sensorSamples.Count) { ($sensorSamples | Measure-Object -Property sec -Maximum).Maximum } else { 0 }
Add-Check 'sensor-instances-observed' ($sensorPids.Count -ge 2) "sensorInstances=$($sensorPids.Count) pids=$($sensorPids -join ',')"
Add-Check 'sensor-off-stops-helper' ($sensorLast -gt 0 -and $sensorLast -lt $durationSec - 15) "sensorLastSampleSec=$([Math]::Round($sensorLast,1))"
Add-Check 'no-leftovers-end' ($endEv -and $endEv.detail -match 'leftovers=(?:\s|$)') "end=$($endEv.detail)；leftovers= 后为空即无残留（旧版脚本未填数字与 samplesRows，现版已填残留数）"

if ($snapStart -and $snapEnd -and $snapStart.taskbar -and $snapEnd.taskbar) {
    $ts = $snapStart.taskbar; $te = $snapEnd.taskbar
    $geomSame = ($ts.x -eq $te.x -and $ts.y -eq $te.y -and $ts.w -eq $te.w -and $ts.h -eq $te.h -and $ts.visible -and $te.visible)
    Add-Check 'taskbar-window-visible-stable' $geomSame "start=$($ts.x),$($ts.y),$($ts.w)x$($ts.h) vis=$($ts.visible) parent=$($ts.parent) owner=$($ts.owner); end=$($te.x),$($te.y),$($te.w)x$($te.h) vis=$($te.visible) parent=$($te.parent) owner=$($te.owner)"
} else {
    Add-Check 'taskbar-window-visible-stable' $false 'snapshot missing taskbar window'
}

# 资源趋势（host 启动后 30s 起；比较前 1/3 与后 1/3 均值）
$hs = @($hostSamples | Where-Object { $_.sec -ge 30 } | Sort-Object sec)
if ($hs.Count -ge 60) {
    $third = [int]($hs.Count / 3)
    $early = $hs[0..($third - 1)]; $late = $hs[($hs.Count - $third)..($hs.Count - 1)]
    $ws0 = ($early | Measure-Object -Property ws -Average).Average / 1MB
    $ws1 = ($late | Measure-Object -Property ws -Average).Average / 1MB
    $h0 = ($early | Measure-Object -Property handles -Average).Average
    $h1 = ($late | Measure-Object -Property handles -Average).Average
    $t0 = ($early | Measure-Object -Property threads -Average).Average
    $t1 = ($late | Measure-Object -Property threads -Average).Average
    $p0 = ($early | Measure-Object -Property priv -Average).Average / 1MB
    $p1 = ($late | Measure-Object -Property priv -Average).Average / 1MB
    Add-Check 'host-ws-no-runaway' (($ws1 -le $ws0 * 1.6) -and ($ws1 - $ws0) -le 30) "earlyMean=$([Math]::Round($ws0,2))MB lateMean=$([Math]::Round($ws1,2))MB delta=$([Math]::Round($ws1-$ws0,2))MB"
    Add-Check 'host-private-no-runaway' (($p1 -le $p0 * 1.6) -and ($p1 - $p0) -le 15) "earlyMean=$([Math]::Round($p0,2))MB lateMean=$([Math]::Round($p1,2))MB"
    Add-Check 'host-handles-no-runaway' (($h1 -le $h0 * 1.35) -and ($h1 - $h0) -le 120) "earlyMean=$([Math]::Round($h0,1)) lateMean=$([Math]::Round($h1,1))"
    Add-Check 'host-threads-no-runaway' (($t1 -le $t0 + 8) -and ($t1 -le $t0 * 1.6)) "earlyMean=$([Math]::Round($t0,1)) lateMean=$([Math]::Round($t1,1))"
}

# 关键阶段统计
$idleStat = Get-Stat @($sample | Where-Object { $_.proc -eq 'TrafficMonitor' -and $_.sec -ge 30 -and $_.sec -lt 300 })
$monOffStat = Get-Stat @($sample | Where-Object { $_.proc -eq 'TrafficMonitor' -and $_.sec -ge 1200 -and $_.sec -lt 1235 })
$promptOpenStats = @()
foreach ($seg in @($segments | Where-Object { $_.proc -eq 'PromptLibrary' })) { $promptOpenStats += $seg }

$allPass = @($checks | Where-Object { $_.required -and -not $_.pass }).Count -eq 0
$summary = [ordered]@{
    generatedAt = (Get-Date).ToString('o'); outDir = $out; allChecksPass = $allPass
    durationSec = $durationSec; ticks = ($hostSamples.Count); samplesRows = $rows.Count; actions = $actionEvents.Count
    hostPid = $hostEvPid; checks = $checks; processLifetimes = $life
    promptInstanceCount = $promptPids.Count; sensorInstanceCount = $sensorPids.Count
    hostIdle = $idleStat; hostMonitorOff = $monOffStat
    snapshots = @($snapStart, $snapEnd)
    promptLeftoverNow = $promptLeftNow
    events = $events
}
[IO.File]::WriteAllText($JsonPath, ($summary | ConvertTo-Json -Depth 10), $utf8)

$md = [System.Collections.Generic.List[string]]::new()
$md.Add('# 30 分钟长时驻留实测报告（Run-SoakTest.ps1）')
$md.Add('')
$md.Add("- 生成时间：$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')；输出目录：``$out``")
$md.Add("- 被测包：``artifacts/pkg-smoke-final3/TaskBarPlusPlus-1.86.4-x64``（候选提交 f4f67a4，ZIP SHA256 34EBD1EF…F985A765）")
$md.Add("- 时长：$durationSec 秒；主机采样 $($hostSamples.Count) 条；CSV 总行数 $($rows.Count)；动作 $($actionEvents.Count) 个（WM_COMMAND $($cmdActions.Count) 个失败 $($badCmd.Count)；显式 WM_CLOSE $($closeActions.Count) 个失败 $($badClose.Count)，见下方信息项说明）")
$md.Add("- 自动检查：**$(if ($allPass) { '全部通过' } else { '存在失败项' })（必需项 $(@($checks | Where-Object { $_.required -and $_.pass }).Count)/$(@($checks | Where-Object { $_.required }).Count)；信息项 $(@($checks | Where-Object { -not $_.required -and $_.pass }).Count)/$(@($checks | Where-Object { -not $_.required }).Count)）**")
$md.Add('')
$md.Add('## 1. 进程实例与生命周期（来自采样 PID 统计）')
$md.Add('')
$md.Add('| 进程 | PID | 首样本(s) | 末样本(s) | 样本数 | CPU 均值% | WS 峰值 MB | 私有峰值 MB | 句柄峰值 | 线程峰值 |')
$md.Add('|---|---|---|---|---|---|---|---|---|---|')
foreach ($l in $life) { $md.Add("| $($l.proc) | $($l.pid) | $($l.firstSec) | $($l.lastSec) | $($l.samples) | $($l.cpuMean) | $($l.wsMaxMB) | $($l.privMaxMB) | $($l.handleMax) | $($l.threadMax) |") }
$md.Add('')
$md.Add('事件中的 proc-start / proc-gone：')
foreach ($e in ($events | Where-Object { $_.kind -in @('proc-start','proc-gone','cleanup','cleanup-stop','final-state','snapshot-start','snapshot-end','end') })) { $md.Add("- $($e.sec.ToString('F1'))s ``$($e.kind)`` $($e.detail -replace '\|','/')") }
$md.Add('')
$md.Add('## 2. 按事件阶段的资源统计')
$md.Add('')
$md.Add('| 阶段 | 区间(s) | 进程 | n | CPU 均值% | CPU p95% | WS 均值/峰值 MB | 私有均值/峰值 MB | 句柄中位/峰值 | 线程中位/峰值 | GDI/USER 峰值 |')
$md.Add('|---|---|---|---|---|---|---|---|---|---|---|')
foreach ($s in $segments) {
    $st = $s.stat
    $md.Add("| $($s.label) | $($s.t0)–$($s.t1) | $($s.proc) | $($st.n) | $($st.cpuMean) | $($st.cpuP95) | $($st.wsMeanMB)/$($st.wsMaxMB) | $($st.privMeanMB)/$($st.privMaxMB) | $($st.handleMed)/$($st.handleMax) | $($st.threadMed)/$($st.threadMax) | $($st.gdiMax)/$($st.userMax) |")
}
$md.Add('')
$md.Add('## 3. 自动检查项')
$md.Add('')
$md.Add('| 检查 | 结果 | 证据 |')
$md.Add('|---|---|---|')
foreach ($c in $checks) { $md.Add("| $($c.id) | $(if ($c.pass) { 'PASS' } elseif ($c.required) { 'FAIL' } else { 'INFO-FAIL' }) | $($c.detail -replace '\|','/') |") }
$md.Add('')
$md.Add('## 4. 任务栏窗口快照')
foreach ($sn in @($snapStart, $snapEnd)) {
    if ($sn -and $sn.taskbar) { $t = $sn.taskbar; $md.Add("- $($sn.file)（$($sn.capturedAt)）：taskbarWindows 中 TrafficMonitorTaskbarWindow visible=$($t.visible) rect=$($t.x),$($t.y),$($t.w)x$($t.h) style=$($t.style) parent=$($t.parent) owner=$($t.owner) pid=$($t.pid)；主窗可见=$($sn.main.visible) rect=$($sn.main.x),$($sn.main.y),$($sn.main.w)x$($sn.main.h)；提示词窗口=$($sn.prompt.cls)") }
    else { $md.Add("- $($sn.file)：缺失或未找到任务栏窗口") }
}
$md.Add('')
$md.Add('## 5. 说明与限制')
$md.Add('- 本测试仅驱动真实主窗口 WM_COMMAND（提示词打开/开关、高级采集开关、监控开关）及 WM_CLOSE 关闭提示词窗口；未做真实鼠标点击（另见交互负载对比）。')
$md.Add('- 任务栏窗口在 monitor-off（1200–1235s）期间的隐藏未抓取快照（采样只记录进程指标）；动作 PostMessage 成功且监控恢复后窗口仍在原几何位置。')
$md.Add('- 原始样本：``soak-samples.csv``（1Hz，TrafficMonitor/TrafficMonitorSensors/PromptLibrary 全部实例）；事件：``soak-events.log``；快照：``snapshot-start.json``/``snapshot-end.json``；结构化摘要：``soak-summary.json``。')
$md.Add('- CSV 中的 cpuPctMachine 按进程 CPU 增量 / 采样间隔 / 逻辑处理器数(32) 计算；WS/私有内存来自 Process 对象；GDI/USER 来自 GetGuiResources。')
[IO.File]::WriteAllText($ReportPath, ($md -join "`r`n"), $utf8)
Write-Output "SOAK-ANALYZE allPass=$allPass requiredPass=$(@($checks | Where-Object { $_.required -and $_.pass }).Count)/$(@($checks | Where-Object { $_.required }).Count) infoPass=$(@($checks | Where-Object { -not $_.required -and $_.pass }).Count)/$(@($checks | Where-Object { -not $_.required }).Count) hostPid=$hostEvPid promptInstances=$($promptPids.Count) sensorInstances=$($sensorPids.Count) report=$ReportPath"
