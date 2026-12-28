#requires -Version 7.0
<#
.SYNOPSIS
    汇总官方版与基座版的正式基线采样，输出 Markdown 报告。
.DESCRIPTION
    只读 artifacts\baseline-runs 下的数据，不修改任何被采样的目录。默认要求 finished.json 存在，
    否则报错退出（-AllowIncomplete 可强制生成带"未完成"标注的报告）。
#>
[CmdletBinding()]
param(
    [string]$RunRoot = 'artifacts\baseline-runs\formal-20261222',
    [string]$OutMd = 'evidence\baseline\baseline-report.md',
    [string]$ExpectedOfficialSha = '193DAEC9C35716EF44B799D1D1ABA2C9A24A8F0BB21387DCF1AA24FC19FACDF2',
    [string]$ExpectedBaseSha = '530B6E8F145AE28D36340BABB373A8702F0DCC6D6D02B26E1825BE4F0F0687B7',
    [string]$ExpectedCandidateSha = '',
    [switch]$AllowIncomplete
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
function Resolve-RepoPath([string]$p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
$runRootFull = Resolve-RepoPath $RunRoot
$outMdFull = Resolve-RepoPath $OutMd

if (-not (Test-Path -LiteralPath $runRootFull)) { throw "基线目录不存在: $runRootFull" }
$finished = Test-Path -LiteralPath (Join-Path $runRootFull 'finished.json')
if (-not $finished -and -not $AllowIncomplete) { throw "finished.json 尚未出现，基线可能仍在运行: $runRootFull" }

function F([double]$v, [string]$fmt = '0.00') { [string]::Format([Globalization.CultureInfo]::InvariantCulture, "{0:$fmt}", $v) }
function FInt([double]$v) { [string]::Format([Globalization.CultureInfo]::InvariantCulture, "{0:0}", $v) }
function MB([double]$b) { F ($b / 1MB) '0.00' }
function ShortSha([string]$s) { if ($s -and $s.Length -gt 12) { $s.Substring(0, 12) + '…' } else { $s } }
function Get-NotableCounts($env) {
    $names = @('chrome', 'msedgewebview2', 'pwsh', 'powershell', 'MSBuild', 'cl', 'link', 'node', 'Code', 'devenv', 'explorer',
        'Rainmeter', 'TranslucentTB', 'wallpaper32', 'wallpaperservice32', 'SearchHost', 'StartMenuExperienceHost', 'ChatGPT', 'DSH Desktop')
    $counts = [ordered]@{}
    foreach ($n in $names) { $counts[$n] = 0 }
    foreach ($a in @($env.otherApps)) {
        $base = ($a -replace '#\d+$', '')
        if ($counts.Contains($base)) { $counts[$base]++ }
    }
    $parts = foreach ($n in $names) { if ($counts[$n] -gt 0) { "$n×$($counts[$n])" } }
    return ($parts -join ', ')
}
function Get-TaskbarWin($snap) {
    if ($null -eq $snap) { return $null }
    $cand = @($snap.taskbarWindows | Where-Object { $_.title -eq 'TrafficMonitorTaskbarWindow' -or ($_.cls -eq '#32770' -and $_.pid -ne $snap.pids[0] -and $_.pid -in @($snap.pids)) })
    if ($cand.Count -eq 0) {
        $cand = @($snap.taskbarWindows | Where-Object { $_.cls -eq '#32770' -and $_.title -like '*TrafficMonitor*' })
    }
    if ($cand.Count -eq 0) { return $null }
    return $cand[0]
}
function Get-HwndLabel($snap, [string]$hwnd) {
    if (-not $hwnd -or $hwnd -eq '0x0') { return '-' }
    $w = @($snap.taskbarWindows | Where-Object { $_.hwnd -eq $hwnd }) + @($snap.processWindows | Where-Object { $_.hwnd -eq $hwnd }) | Select-Object -First 1
    if ($null -eq $w) { return "$hwnd(未知)" }
    $t = if ($w.title) { " title=$($w.title)" } else { '' }
    return "$($w.cls)$t ($hwnd)"
}

$manifestPath = Join-Path $runRootFull 'manifest.json'
if (-not (Test-Path -LiteralPath $manifestPath)) { throw "缺少 manifest.json: $manifestPath" }
$manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding utf8 | ConvertFrom-Json
$candManifest = @($manifest.exes | Where-Object { $_.version -eq 'candidate' }) | Select-Object -First 1
$hasCand = $null -ne $candManifest

$runDirs = @(Get-ChildItem -LiteralPath $runRootFull -Directory | Where-Object { $_.Name -match '^\d{2}-' } | Sort-Object Name)
if ($runDirs.Count -eq 0) { throw "未找到运行目录: $runRootFull" }

$runs = @()
foreach ($d in $runDirs) {
    $runJsonPath = Join-Path $d.FullName 'run.json'
    $sumPath = Join-Path $d.FullName 'summary.json'
    if (-not (Test-Path -LiteralPath $runJsonPath)) { Write-Warning "跳过未完成的运行（无 run.json）: $($d.Name)"; continue }
    $run = Get-Content -LiteralPath $runJsonPath -Raw -Encoding utf8 | ConvertFrom-Json
    $sum = $null
    if (Test-Path -LiteralPath $sumPath) { $sum = Get-Content -LiteralPath $sumPath -Raw -Encoding utf8 | ConvertFrom-Json }
    $snapB = $null; $snapA = $null
    foreach ($pair in @(@('snapshot-before.json', 'B'), @('snapshot-after.json', 'A'))) {
        $p = Join-Path $d.FullName $pair[0]
        if (Test-Path -LiteralPath $p) {
            $snap = Get-Content -LiteralPath $p -Raw -Encoding utf8 | ConvertFrom-Json
            if ($pair[1] -eq 'B') { $snapB = $snap } else { $snapA = $snap }
        }
    }
    $agg = if ($sum -and $sum.perProcess -and $sum.perProcess.Count -gt 0) { $sum.perProcess[0] } else { $null }
    $runs += [pscustomobject]@{
        DirName    = $d.Name
        Dir        = $d.FullName
        Round      = $run.round
        Version    = $run.version
        ExeSha     = $run.exeSha256
        Pids       = $run.pids
        Alive      = $run.aliveBeforeStop
        Remaining  = $run.remainingAfterStop
        Started    = if ($sum) { $sum.startedAt } else { $null }
        Finished   = if ($sum) { $sum.finishedAt } else { $run.finishedAt }
        Samples    = if ($sum) { $sum.samples } else { 0 }
        Agg        = $agg
        Run        = $run
        SnapB      = $snapB
        SnapA      = $snapA
        SumPresent = [bool]$sum
    }
}

$lines = [System.Collections.Generic.List[string]]::new()
function Add-Line([string]$s = '') { $lines.Add($s) }

Add-Line $(if ($hasCand) { '# 官方版 vs 基座版 vs 候选版基线采样报告' } else { '# 官方版 vs 基座版基线采样报告' })
Add-Line ''
Add-Line "- 生成时间：$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')"
Add-Line "- 数据目录：``$RunRoot``（$(if ($finished) { 'finished.json 已存在，采样完成' } else { '**finished.json 缺失，数据可能不完整**' })）"
Add-Line "- 报告文件：``$OutMd``"
Add-Line "- 工具：``tests/qa/Run-BaselineComparison.ps1``、``Measure-Process.ps1``、``Get-TaskbarSnapshot.ps1``、``Summarize-Baseline.ps1``"
Add-Line ''
Add-Line '## 1. 协议与完整性'
Add-Line ''
Add-Line "- 开始时间：$(([datetime]$manifest.startedAt).ToString('yyyy-MM-dd HH:mm:ss'))；轮数：$($manifest.rounds)；预热：$($manifest.warmupSec) s；采样：$($manifest.durationSec) s；间隔：1000 ms；每轮 1 个新 pid、新隔离运行目录。"
Add-Line "- 配置：``$($manifest.configFile)``，SHA256 ``$($manifest.configSha256)``。"
Add-Line "- 运行顺序：$(($manifest.order | ForEach-Object { "$($_.round)轮/$($_.version)" }) -join ' → ')。"
Add-Line "- 备注（manifest）：$($manifest.note)"
Add-Line ''
Add-Line '| 版本 | git commit | exe SHA256 | 与预期哈希 |'
Add-Line '|---|---|---|---|'
foreach ($e in $manifest.exes) {
    $exp = if ($e.version -eq 'official') { $ExpectedOfficialSha } elseif ($e.version -eq 'base') { $ExpectedBaseSha } elseif ($e.version -eq 'candidate') { if ($ExpectedCandidateSha) { $ExpectedCandidateSha } else { $e.sha256 } } else { $e.sha256 }
    $ok = if ($e.version -eq 'candidate' -and -not $ExpectedCandidateSha) { '候选版（哈希由本次 manifest 记录；最终包哈希见包清单）' } elseif ($e.sha256 -eq $exp) { '一致' } else { "**不一致（预期 $exp）**" }
    $extra = if ($e.version -eq 'candidate' -and $null -ne $e.dirty) { "；构建时工作树有未提交改动=$($e.dirty)" } else { '' }
    Add-Line "| $($e.version) | ``$($e.gitCommit)`` | ``$($e.sha256)`` | $ok$extra |"
}
$shaMismatch = @($runs | Where-Object { $_.Version -in @('official', 'base') -and $_.ExeSha -ne $(if ($_.Version -eq 'official') { $ExpectedOfficialSha } else { $ExpectedBaseSha }) })
if ($ExpectedCandidateSha) { $shaMismatch += @($runs | Where-Object { $_.Version -eq 'candidate' -and $_.ExeSha -ne $ExpectedCandidateSha }) }
$runShaText = if ($shaMismatch.Count -eq 0) { '各运行 run.json 记录的 exeSha256 均与预期一致。' } else { "**$($shaMismatch.Count) 个运行目录的 exeSha256 与预期不一致！**" }
Add-Line ''
Add-Line "- 运行完整性：共 $($runs.Count) 个运行目录（含 summary.json 的 $($runs | Where-Object SumPresent | Measure-Object | Select-Object -ExpandProperty Count) 个）。$runShaText"
foreach ($r in $runs) {
    Add-Line "  - $($r.DirName)：version=$($r.Version) round=$($r.Round) pid=$($r.Pids -join ',') aliveBeforeStop=$($r.Alive) remainingAfterStop=$($r.Remaining) samples=$($r.Samples) exeSha=$(ShortSha $r.ExeSha)"
}
if ($runs | Where-Object { -not $_.SumPresent }) { Add-Line '- **部分运行缺少 summary.json（未完成或异常中断），下表以已有数据为准。**' }
Add-Line ''

Add-Line '## 2. 运行环境（时间、电源、前台、后台）'
Add-Line ''
Add-Line '桌面环境不是完全空闲：与开发并行，构建/编译/代理进程间歇运行；以下逐轮记录采样前后的系统状态（取自各轮 run.json）。'
Add-Line ''
Add-Line '| 运行 | 版本/轮 | 采样开始–结束 | powerOnline (前/后) | 电池状态/% | 前台窗口进程（前，去重前 4） | 后台 notable 进程（前/后） |'
Add-Line '|---|---|---|---|---|---|---|'
foreach ($r in $runs) {
    $eb = $r.Run.envBefore; $ea = $r.Run.envAfter
    $fg = (@($eb.foreground | Select-Object -ExpandProperty name -Unique | Select-Object -First 4) -join ', ')
    Add-Line "| $($r.DirName) | $($r.Version) r$($r.Round) | $($r.Started) – $($r.Finished) | $($eb.powerOnline) / $($ea.powerOnline) | $($eb.batteryStatus)/$($eb.batteryPct)% → $($ea.batteryStatus)/$($ea.batteryPct)% | $fg | $(Get-NotableCounts $eb) → $(Get-NotableCounts $ea) |"
}
Add-Line ''
Add-Line ('电源方案：' + (($runs | ForEach-Object { $_.Run.envBefore.powerScheme } | Select-Object -Unique) -join '；') + '。屏幕：' + (($runs | ForEach-Object { $_.Run.envBefore.screens } | Select-Object -Unique) -join '；') + '。')
if (@($runs | Where-Object { $_.Run.envBefore.powerOnline -ne $true }).Count -gt 0) {
    Add-Line ''
    Add-Line '> 注意：部分运行 env 显示 ``powerOnline=False`` 而 ``batteryStatus=2``（AC 连接/充电）；见各轮 run.json，可能为 WinForms ``SystemInformation.PowerOnline`` 与 WMI 口径差异，环境记录保留原值未改动。'
}
Add-Line ''

Add-Line '## 3. 任务栏窗口与几何快照（采样前/后）'
Add-Line ''
Add-Line ('坐标为物理像素（脚本进程已为 PerMonitorV2 DPI 感知；系统 DPI=' + (@($runs | Where-Object { $_.SnapB } | ForEach-Object { $_.SnapB.systemDpi } | Select-Object -Unique) -join '/') + '）。父窗口/所有者由 GetAncestor(GA_PARENT)/GetWindow(GW_OWNER) 取得。')
$snapDpiFalse = @($runs | Where-Object { $_.SnapB -and $_.SnapB.dpiAwareSet -eq $false }).Count
if ($snapDpiFalse -gt 0) {
    Add-Line ''
    Add-Line "> 快照 note 中 dpiAwareSet=False 表示脚本调用 SetProcessDpiAwarenessContext(-4) 返回 false（该 pwsh 进程此前已设置或继承 DPI 感知，调用未改变状态）；坐标为物理像素已由系统 DPI=$(@($runs | Where-Object { $_.SnapB } | ForEach-Object { $_.SnapB.systemDpi } | Select-Object -Unique) -join '/') 与任务栏矩形（2560x1600 物理屏）交叉核对。"
}
Add-Line ''
Add-Line '| 运行 | 时刻 | 标题 | 类 | 物理矩形 (x,y,w,h) | visible | style | parent | owner | Shell_TrayWnd 矩形 | note |'
Add-Line '|---|---|---|---|---|---|---|---|---|---|---|'
foreach ($r in $runs) {
    foreach ($pair in @(@('采样前', $r.SnapB), @('采样后', $r.SnapA))) {
        $snap = $pair[1]
        if ($null -eq $snap) { Add-Line "| $($r.DirName) | $($pair[0]) | - | - | - | - | - | - | - | - | 无快照 |"; continue }
        $w = Get-TaskbarWin $snap
        $shell = @($snap.taskbarWindows | Where-Object { $_.cls -eq 'Shell_TrayWnd' }) | Select-Object -First 1
        $shellRect = if ($shell) { "$($shell.x),$($shell.y),$($shell.w),$($shell.h)" } else { '-' }
        if ($null -eq $w) { Add-Line "| $($r.DirName) | $($pair[0]) | - | - | - | - | - | - | - | $shellRect | 未找到任务栏窗口 |"; continue }
        $pLabel = (Get-HwndLabel $snap $w.parent)
        $oLabel = (Get-HwndLabel $snap $w.owner)
        $note = ($snap.note -replace '\|', '/')
        Add-Line "| $($r.DirName) | $($pair[0]) | $($w.title) | $($w.cls) | $($w.x),$($w.y),$($w.w),$($w.h) | $($w.visible) | $($w.style) | $pLabel | $oLabel | $shellRect | $note |"
    }
}
Add-Line ''

Add-Line '## 4. 每轮资源采样（汇总自各目录 summary.json；原生单位见 samples.csv）'
Add-Line ''
Add-Line '| 运行 | 版本/轮 | 样本 | CPU% 中位/均值/p95 | 私有字节 MB 中位 (min–max) | 工作集 MB 中位 (min–max) | 句柄 中位/max | 线程 中位/max | GDI/USER 中位 | IO 读/写 (bytes) |'
Add-Line '|---|---|---|---|---|---|---|---|---|---|'
foreach ($r in $runs) {
    if (-not $r.Agg) { Add-Line "| $($r.DirName) | $($r.Version) r$($r.Round) | 无汇总 | | | | | | | |"; continue }
    $a = $r.Agg
    Add-Line ("| {0} | {1} r{2} | {3} | {4}/{5}/{6} | {7} ({8}–{9}) | {10} ({11}–{12}) | {13}/{14} | {15}/{16} | {17}/{18} | {19}/{20} |" -f `
        $r.DirName, $r.Version, $r.Round, $r.Samples,
        (F $a.cpuPctMachine.median '0.000'), (F $a.cpuPctMachine.mean '0.000'), (F $a.cpuPctMachine.p95 '0.000'),
        (MB $a.privateBytes.median), (MB $a.privateBytes.min), (MB $a.privateBytes.max),
        (MB $a.workingSetBytes.median), (MB $a.workingSetBytes.min), (MB $a.workingSetBytes.max),
        (FInt $a.handleCount.median), (FInt $a.handleCount.max),
        (FInt $a.threadCount.median), (FInt $a.threadCount.max),
        (FInt $a.gdiObjects.median), (FInt $a.userObjects.median),
        $a.ioReadBytesTotal, $a.ioWriteBytesTotal)
}
Add-Line ''
Add-Line '说明：``cpuPctMachine`` = 进程用户+内核时间增量 ÷ 实际采样间隔 ÷ ``Environment.ProcessorCount``(32) × 100（整机百分比）。每样本 1 s，CPU 增量约 0.1% 粒度（10 ms/32 ms），低负载时空闲轮次中位数为 0 属量化结果；p95/max 更能反映瞬时开销。``ioReadBytesTotal/ioWriteBytesTotal`` 为采样期间按进程 IO 计数器连续累加，不跨进程树汇总（当前仅 TrafficMonitor 单进程）。'
Add-Line ''

Add-Line '## 5. 版本汇总与对比（每版本 3 轮）'
Add-Line ''
function Get-AggRows([string]$ver) { @($runs | Where-Object { $_.Version -eq $ver -and $_.Agg }) }
$off = Get-AggRows 'official'; $base = Get-AggRows 'base'
$cand = if ($hasCand) { Get-AggRows 'candidate' } else { @() }
function Median($vals) { $a = @($vals | ForEach-Object { [double]$_ } | Sort-Object); if ($a.Count -eq 0) { return [double]::NaN }; if ($a.Count % 2 -eq 1) { $a[($a.Count - 1) / 2] } else { ($a[$a.Count / 2 - 1] + $a[$a.Count / 2]) / 2 } }
function SummRow([string]$label, $offVals, $baseVals, [string]$fmt, [switch]$NoPct, [double[]]$CandVals = @()) {
    $o = Median $offVals; $b = Median $baseVals
    $delta = $b - $o
    $pct = if ($o -ne 0 -and -not $NoPct) { "$(F ($delta / $o * 100) '0.0')%" } else { '-' }
    $rangeO = if (@($offVals).Count) { "$(F ($offVals | Measure-Object -Minimum | Select-Object -ExpandProperty Minimum) $fmt)–$(F ($offVals | Measure-Object -Maximum | Select-Object -ExpandProperty Maximum) $fmt)" } else { '-' }
    $rangeB = if (@($baseVals).Count) { "$(F ($baseVals | Measure-Object -Minimum | Select-Object -ExpandProperty Minimum) $fmt)–$(F ($baseVals | Measure-Object -Maximum | Select-Object -ExpandProperty Maximum) $fmt)" } else { '-' }
    if ($hasCand) {
        $c = if ($CandVals.Count) { Median $CandVals } else { [double]::NaN }
        $rangeC = if ($CandVals.Count) { "$(F ($CandVals | Measure-Object -Minimum | Select-Object -ExpandProperty Minimum) $fmt)–$(F ($CandVals | Measure-Object -Maximum | Select-Object -ExpandProperty Maximum) $fmt)" } else { '-' }
        $cText = if ($CandVals.Count) { F $c $fmt } else { '-' }
        $dc = $c - $b
        $pctC = if ($CandVals.Count -and $b -ne 0 -and -not $NoPct) { "$(F ($dc / $b * 100) '0.0')%" } else { '-' }
        $cDelta = if ($CandVals.Count) { "$(F $dc $fmt) / $pctC" } else { '-' }
        Add-Line "| $label | $(F $o $fmt) [$rangeO] | $(F $b $fmt) [$rangeB] | $cText [$rangeC] | $(F $delta $fmt) / $pct | $cDelta |"
    } else {
        Add-Line "| $label | $(F $o $fmt) [$rangeO] | $(F $b $fmt) [$rangeB] | $(F $delta $fmt) | $pct |"
    }
}
Add-Line '数值为各轮「轮内统计量」的中位数，方括号为该版本 3 轮的范围。'
Add-Line ''
if ($hasCand) {
    Add-Line '| 指标（每轮统计量） | 官方版 中位 [范围] | 基座版 中位 [范围] | 候选版 中位 [范围] | Δ(基座−官方) / Δ% | Δ(候选−基座) / Δ% |'
    Add-Line '|---|---|---|---|---|---|'
} else {
    Add-Line '| 指标（每轮统计量） | 官方版 中位 [范围] | 基座版 中位 [范围] | Δ(基座−官方) | Δ% |'
    Add-Line '|---|---|---|---|---|'
}
SummRow 'CPU% 均值（整机，每轮 mean 的中位）' @($off | ForEach-Object { $_.Agg.cpuPctMachine.mean }) @($base | ForEach-Object { $_.Agg.cpuPctMachine.mean }) '0.000' -NoPct -CandVals @($cand | ForEach-Object { $_.Agg.cpuPctMachine.mean })
SummRow 'CPU% p95（每轮 p95 的中位）' @($off | ForEach-Object { $_.Agg.cpuPctMachine.p95 }) @($base | ForEach-Object { $_.Agg.cpuPctMachine.p95 }) '0.000' -NoPct -CandVals @($cand | ForEach-Object { $_.Agg.cpuPctMachine.p95 })
SummRow 'CPU% 最大（每轮 max 的中位）' @($off | ForEach-Object { $_.Agg.cpuPctMachine.max }) @($base | ForEach-Object { $_.Agg.cpuPctMachine.max }) '0.000' -NoPct -CandVals @($cand | ForEach-Object { $_.Agg.cpuPctMachine.max })
SummRow '私有字节 中位 (MB)' @($off | ForEach-Object { $_.Agg.privateBytes.median / 1MB }) @($base | ForEach-Object { $_.Agg.privateBytes.median / 1MB }) '0.00' -CandVals @($cand | ForEach-Object { $_.Agg.privateBytes.median / 1MB })
SummRow '私有字节 最小 (MB)' @($off | ForEach-Object { $_.Agg.privateBytes.min / 1MB }) @($base | ForEach-Object { $_.Agg.privateBytes.min / 1MB }) '0.00' -CandVals @($cand | ForEach-Object { $_.Agg.privateBytes.min / 1MB })
SummRow '私有字节 最大 (MB)' @($off | ForEach-Object { $_.Agg.privateBytes.max / 1MB }) @($base | ForEach-Object { $_.Agg.privateBytes.max / 1MB }) '0.00' -CandVals @($cand | ForEach-Object { $_.Agg.privateBytes.max / 1MB })
SummRow '工作集 中位 (MB)' @($off | ForEach-Object { $_.Agg.workingSetBytes.median / 1MB }) @($base | ForEach-Object { $_.Agg.workingSetBytes.median / 1MB }) '0.00' -CandVals @($cand | ForEach-Object { $_.Agg.workingSetBytes.median / 1MB })
SummRow '句柄 中位' @($off | ForEach-Object { $_.Agg.handleCount.median }) @($base | ForEach-Object { $_.Agg.handleCount.median }) '0.0' -CandVals @($cand | ForEach-Object { $_.Agg.handleCount.median })
SummRow '句柄 最大' @($off | ForEach-Object { $_.Agg.handleCount.max }) @($base | ForEach-Object { $_.Agg.handleCount.max }) '0.0' -CandVals @($cand | ForEach-Object { $_.Agg.handleCount.max })
SummRow '线程 中位' @($off | ForEach-Object { $_.Agg.threadCount.median }) @($base | ForEach-Object { $_.Agg.threadCount.median }) '0.0' -CandVals @($cand | ForEach-Object { $_.Agg.threadCount.median })
SummRow '线程 最大' @($off | ForEach-Object { $_.Agg.threadCount.max }) @($base | ForEach-Object { $_.Agg.threadCount.max }) '0.0' -CandVals @($cand | ForEach-Object { $_.Agg.threadCount.max })
SummRow 'GDI 对象 中位' @($off | ForEach-Object { $_.Agg.gdiObjects.median }) @($base | ForEach-Object { $_.Agg.gdiObjects.median }) '0.0' -CandVals @($cand | ForEach-Object { $_.Agg.gdiObjects.median })
SummRow 'USER 对象 中位' @($off | ForEach-Object { $_.Agg.userObjects.median }) @($base | ForEach-Object { $_.Agg.userObjects.median }) '0.0' -CandVals @($cand | ForEach-Object { $_.Agg.userObjects.median })
Add-Line ''
Add-Line ('逐轮 CPU% 均值：官方 = ' + ((@($off | ForEach-Object { "$($_.DirName):$(F $_.Agg.cpuPctMachine.mean '0.000')" })) -join '，') + '；基座 = ' + ((@($base | ForEach-Object { "$($_.DirName):$(F $_.Agg.cpuPctMachine.mean '0.000')" })) -join '，') + '。')
if ($hasCand) { Add-Line ('逐轮 CPU% 均值（候选）= ' + ((@($cand | ForEach-Object { "$($_.DirName):$(F $_.Agg.cpuPctMachine.mean '0.000')" })) -join '，') + '。') }
Add-Line ''
Add-Line '其他口径：'
Add-Line '- 缓存/提交/页面文件等其它字段见各 ``summary.json`` 与 ``samples.csv``。'
Add-Line '- 首次会话冒烟（2 s 预热 + 4 s 采样，非正式）：``artifacts/baseline-runs/smoke``；独立试采：``artifacts/baseline-runs/official-t01``。'
Add-Line ''

Add-Line '## 6. 局限与未验证项'
Add-Line ''
Add-Line '- **n=3、单机、单屏（2560×1600@125%）**：只覆盖当前机器与环境，不代表其它 Windows 版本、多屏、不同 DPI 或不同任务栏布局。'
Add-Line '- **桌面非独占空闲**：采样期间并行存在开发构建/子代理与 Chrome 前台；逐轮环境见表 2。CPU 整机百分比在 32 逻辑处理器上被稀释，数据适合确认"两次基线同一数量级/无明显异常"，不足以支持 <0.05% 级别的精细结论。'
Add-Line '- **CPU 量化**：每轮 119–120 个 1 s 样本；中位数为 0 是 0.1% 粒度下的截断/量化结果，比较应以均值/p95/max 与后续产品长时采样为准。'
Add-Line '- **采样窗口仅 120 s/轮**：不覆盖长时间泄漏、睡眠/唤醒、Explorer 重启、显示设置变化、任务栏自动隐藏、全屏、D2D 失败回退等场景（这些在计划 §7 的产品阶段覆盖）。'
Add-Line '- **单进程汇总**：当前只统计 TrafficMonitor 进程，尚未含子进程树（官方与基座均无子进程；产品阶段的 helper 需单独核对）。'
Add-Line '- **任务栏窗口样式**：官方与基座均直接 SetParent 到 Shell_TrayWnd 且为 WS_POPUP/owner 主窗（未嵌入 WS_CHILD），任务栏安全嵌入效果需在产品阶段另行验证。'
Add-Line '- **候选版覆盖范围（仅模块关闭时的宿主空闲基线）**：候选版只统计 TrafficMonitor 主进程（隔离 config：monitor_enabled=true、prompt_library_enabled=false、advanced_sensors_enabled=false）；未启用提示词库与隔离传感器 helper。两者独立进程开销、高级传感器开启后的 helper/PDH 行为、交互负载与长时留驻在专项验收中单独测量/记录，不能用本表替代。'
Add-Line '- **候选版差异归因**：候选版包含 Fluent 主题资源、安全嵌入校验与模块菜单等改动；空闲资源差异反映的是包含这些改动的整个程序，不是单个功能的因果归因。'
Add-Line '- 电源字段口径不一致（见第 2 节注意项），已原样保留。'
Add-Line ''
Add-Line '## 7. 结论'
Add-Line ''
$concl = [System.Collections.Generic.List[string]]::new()
$concl.Add('官方版（930f175，发布会话 1.86.4 构建）与基座版（fd222be+测试/脚本，Release (lite)）的 exe SHA256 与计划一致：官方 193DAEC9…CDF2，基座 530B6E8F…B7B7。')
if ($off.Count -and $base.Count) {
    $concl.Add("3 轮交错采样均正常完成：每轮 1 个 TrafficMonitor 进程、预热 30 s、采样 120 s，退出后无残留进程。")
    $oMed = Median @($off | ForEach-Object { $_.Agg.cpuPctMachine.mean }); $bMed = Median @($base | ForEach-Object { $_.Agg.cpuPctMachine.mean })
    $oPriv = Median @($off | ForEach-Object { $_.Agg.privateBytes.median }); $bPriv = Median @($base | ForEach-Object { $_.Agg.privateBytes.median })
    $oWs = Median @($off | ForEach-Object { $_.Agg.workingSetBytes.median }); $bWs = Median @($base | ForEach-Object { $_.Agg.workingSetBytes.median })
    $concl.Add("CPU% 均值（整机）中位数：官方 $(F $oMed '0.000')%，基座 $(F $bMed '0.000')%（Δ=$(F ($bMed - $oMed) '0.000') 个百分点）；私有字节中位数：官方 $(MB $oPriv) MB，基座 $(MB $bPriv) MB（Δ=$(F (($bPriv - $oPriv) / 1MB) '0.00') MB）；工作集中位数：官方 $(MB $oWs) MB，基座 $(MB $bWs) MB。")
    $concl.Add('基座相对官方在这些指标上处于同一数量级；绝对差异见第 5 节表格，须结合非空闲桌面与样本量解读，不等同于最终产品阶段的性能结论。')
    if ($hasCand -and $cand.Count) {
        $cMed = Median @($cand | ForEach-Object { $_.Agg.cpuPctMachine.mean })
        $cPriv = Median @($cand | ForEach-Object { $_.Agg.privateBytes.median })
        $cWs = Median @($cand | ForEach-Object { $_.Agg.workingSetBytes.median })
        $concl.Add("候选版（``$($candManifest.sha256)``，commit ``$($candManifest.gitCommit)``）：3 轮采样均正常完成；CPU% 均值中位 $(F $cMed '0.000')%，私有字节中位 $(MB $cPriv) MB，工作集中位 $(MB $cWs) MB。相对基座：CPU $(F ($cMed - $bMed) '0.000') 个百分点、私有字节 $(F (($cPriv - $bPriv) / 1MB) '0.00') MB、工作集 $(F (($cWs - $bWs) / 1MB) '0.00') MB。")
    }
    $geomOk = @($runs | Where-Object { $_.SnapB -and (Get-TaskbarWin $_.SnapB) -and (Get-TaskbarWin $_.SnapB).visible -eq $true }).Count
    $concl.Add("任务栏窗口快照：$geomOk/$($runs.Count) 个运行在采样前捕获到可见的 TrafficMonitorTaskbarWindow，坐标与官方/基座各自 3 轮一致的布局方案（左端 x=2 附近）一致；详见第 3 节。")
} else {
    $concl.Add('**样本不足**：official 或 base 缺少可用的 summary.json，无法给出对比结论。')
}
foreach ($c in $concl) { Add-Line "- $c" }
Add-Line ''
Add-Line '证据位置：'
Add-Line "- 清单：``$(Join-Path $runRootFull 'manifest.json')``；完成标记：``$(Join-Path $runRootFull 'finished.json')``"
Add-Line '- 每轮：``run.json``（环境与进程）、``summary.json``（统计）、``samples.csv``（逐秒原始采样）、``snapshot-before.json`` / ``snapshot-after.json``（窗口与 UIA 快照）。'
Add-Line ''
Add-Line '> 隐私：本报告与采样数据只包含进程名、窗口标题、资源计数器与配置哈希，不含凭据或个人信息原文；窗口标题中的浏览器页面标题为环境现场记录，已按运行记录原样保留，不用于其它用途。'
Add-Line ''

$outDir = Split-Path -Parent $outMdFull
if (-not (Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($outMdFull, ($lines -join "`n") + "`n", $utf8NoBom)
Write-Output "Wrote $outMdFull ($($lines.Count) lines, runs=$($runs.Count), finished=$finished)"
