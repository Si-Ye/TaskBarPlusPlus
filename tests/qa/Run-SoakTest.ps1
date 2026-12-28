#Requires -Version 7
<#
.SYNOPSIS
  30 分钟长时驻留 + 多轮模块开关实测（候选最终包）。
.DESCRIPTION
  从最终便携包复制干净运行目录，预置 [modules] 全部启用（默认关闭的功能按测试打开），
  1 Hz 采样 TrafficMonitor/TrafficMonitorSensors/PromptLibrary 全部进程实例（含短命实例生命周期事件），
  按时间表通过宿主 WM_COMMAND 做多轮传感器/提示词库/监控开关与提示词库窗口开关，
  产出 soak-samples.csv、soak-events.log、snapshot-start/end.json、soak-summary.json。
  只写本脚本产生的 artifacts/soak-final 运行目录，不修改包内文件，不改系统设置。
#>
param(
    [string]$SourceDir = 'artifacts\pkg-smoke-final3\TaskBarPlusPlus-1.86.4-x64',
    [string]$OutDir = 'artifacts\soak-final',
    [int]$DurationMin = 30,
    [int]$WarmupSec = 8
)
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
if (-not [IO.Path]::IsPathRooted($SourceDir)) { $SourceDir = Join-Path $root $SourceDir }
if (-not [IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path $root $OutDir }
if (-not (Test-Path -LiteralPath (Join-Path $SourceDir 'TrafficMonitor.exe'))) { throw "SourceDir 缺 TrafficMonitor.exe: $SourceDir" }
$DurationSec = $DurationMin * 60

$existing = @(Get-Process | Where-Object { $_.ProcessName -in @('TrafficMonitor', 'TrafficMonitorSensors', 'PromptLibrary') })
if ($existing.Count -gt 0) { throw "已有被测进程运行，拒绝启动以免单实例/串扰: $($existing.ProcessName -join ',')" }

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$run = Join-Path $OutDir 'run'
if (Test-Path -LiteralPath $run) {
    $resolvedRun = (Resolve-Path -LiteralPath $run).Path
    if (-not $resolvedRun.StartsWith($OutDir, [StringComparison]::OrdinalIgnoreCase)) { throw "run 目录越界: $resolvedRun" }
    Remove-Item -LiteralPath $resolvedRun -Recurse -Force
}
New-Item -ItemType Directory -Path $run | Out-Null
foreach ($f in @('TrafficMonitor.exe', 'TrafficMonitorSensors.exe', 'PromptLibrary.exe', 'default_config.ini', 'global_cfg.ini')) {
    Copy-Item -LiteralPath (Join-Path $SourceDir $f) -Destination (Join-Path $run $f) -Force
}
$cfg = @'
[config]
hide_main_window = true
show_task_bar_wnd = true
[general]
monitor_time_span = 1000
show_notify_icon = true
[task_bar]
tbar_display_item = 4194319
task_bar_wnd_on_left = true
disable_d2d = true
[modules]
monitor_enabled = true
prompt_library_enabled = true
portable_prompts = true
prompt_library_hotkey = Ctrl+Shift+P
advanced_sensors_enabled = true
gpu_counters_enabled = false
hwinfo_shared_enabled = false
'@
[IO.File]::WriteAllText((Join-Path $run 'config.ini'), $cfg, [Text.UTF8Encoding]::new($false))

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class SoakNative
{
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [StructLayout(LayoutKind.Sequential)]
    public struct SYSTEM_POWER_STATUS { public byte ACLineStatus; public byte BatteryFlag; public byte BatteryLifePercent; public byte SystemStatusFlag; public uint BatteryLifeTime; public uint BatteryFullLifeTime; }

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr hProcess, uint flags);
    [DllImport("kernel32.dll")] public static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS s);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);

    public static IntPtr FindMainWindow(int pid)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr l)
        {
            uint p; GetWindowThreadProcessId(h, out p);
            if ((int)p != pid) return true;
            var sb = new StringBuilder(256); GetClassNameW(h, sb, 256);
            string c = sb.ToString();
            if (c.StartsWith("TrafficMonitor_", StringComparison.Ordinal))
            {
                var tb = new StringBuilder(256); GetWindowTextW(h, tb, 256);
                if (tb.ToString() == "TaskBarPlusPlus" || tb.ToString() == "TrafficMonitor") { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetPropW(IntPtr h, string key);
    public static IntPtr FindPromptWindow(IntPtr owner)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr l) {
            if (owner!=IntPtr.Zero && GetPropW(h,"TBPP.Controller")==owner) {found=h;return false;}
            return true;
        },IntPtr.Zero);
        return found;
    }

    public static IntPtr FindShellChildByTitle(string title)
    {
        IntPtr shell = FindWindowW("Shell_TrayWnd", null);
        if (shell == IntPtr.Zero) return IntPtr.Zero;
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(shell, delegate(IntPtr h, IntPtr l)
        {
            var sb = new StringBuilder(256); GetWindowTextW(h, sb, 256);
            if (sb.ToString() == title) { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static int GetGdi(int pid)
    {
        IntPtr h = OpenProcess(0x1000, false, pid);
        if (h == IntPtr.Zero) return -1;
        try { return (int)GetGuiResources(h, 0); } finally { CloseHandle(h); }
    }

    public static int GetUser(int pid)
    {
        IntPtr h = OpenProcess(0x1000, false, pid);
        if (h == IntPtr.Zero) return -1;
        try { return (int)GetGuiResources(h, 1); } finally { CloseHandle(h); }
    }

    public static string RectOf(IntPtr h)
    {
        RECT r;
        if (!GetWindowRect(h, out r)) return "n/a";
        return string.Format("{0},{1},{2},{3} visible={4}", r.Left, r.Top, r.Right - r.Left, r.Bottom - r.Top, IsWindowVisible(h));
    }

    public static string Power()
    {
        SYSTEM_POWER_STATUS s;
        if (!GetSystemPowerStatus(out s)) return "power=unknown";
        return string.Format("acLine={0};batteryFlag={1};batteryPercent={2}", s.ACLineStatus, s.BatteryFlag, s.BatteryLifePercent);
    }
}
'@

[void][SoakNative]::SetProcessDpiAwarenessContext([IntPtr](-4))

$eventsLog = Join-Path $OutDir 'soak-events.log'
$samplesCsv = Join-Path $OutDir 'soak-samples.csv'
$summaryJson = Join-Path $OutDir 'soak-summary.json'
Remove-Item -LiteralPath $eventsLog, $samplesCsv, $summaryJson -ErrorAction SilentlyContinue
$utf8 = [Text.UTF8Encoding]::new($false)
$sw = [Diagnostics.Stopwatch]::StartNew()
function Write-Event([string]$kind, [string]$detail) {
    $line = "{0,8:F1}s {1:yyyy-MM-ddTHH:mm:ss.fffzzz} [{2}] {3}" -f $sw.Elapsed.TotalSeconds, (Get-Date), $kind, $detail
    [IO.File]::AppendAllText($eventsLog, $line + "`r`n", $utf8)
    Write-Host $line
}

$procNames = @('TrafficMonitor', 'TrafficMonitorSensors', 'PromptLibrary')
$csv = [IO.StreamWriter]::new($samplesCsv, $false, [Text.UTF8Encoding]::new($false))
$csv.WriteLine('elapsedSec,timestamp,proc,pid,cpuPctMachine,workingSetBytes,privateBytes,handleCount,threadCount,gdiObjects,userObjects,cpuTotalSec,startTime')
$csv.Flush()

$actions = @(
    @{s=300;  kind='cmd';   id=33667; name='open-prompt-1'},
    @{s=420;  kind='cmd';   id=33670; name='sensors-off-1'},
    @{s=434;  kind='cmd';   id=33670; name='sensors-on-1'},
    @{s=600;  kind='cmd';   id=33669; name='prompt-disable-1'},
    @{s=612;  kind='cmd';   id=33669; name='prompt-enable-1'},
    @{s=616;  kind='cmd';   id=33667; name='open-prompt-2'},
    @{s=720;  kind='close'; name='close-prompt-1'},
    @{s=728;  kind='cmd';   id=33667; name='open-prompt-3'},
    @{s=790;  kind='cmd';   id=33670; name='sensors-off-2'},
    @{s=802;  kind='cmd';   id=33670; name='sensors-on-2'},
    @{s=850;  kind='cmd';   id=33669; name='prompt-disable-2'},
    @{s=862;  kind='cmd';   id=33669; name='prompt-enable-2'},
    @{s=866;  kind='cmd';   id=33667; name='open-prompt-4'},
    @{s=1080; kind='close'; name='close-prompt-2'},
    @{s=1088; kind='cmd';   id=33667; name='open-prompt-5'},
    @{s=1200; kind='cmd';   id=33666; name='monitor-off-1'},
    @{s=1235; kind='cmd';   id=33666; name='monitor-on-1'},
    @{s=1380; kind='cmd';   id=33670; name='sensors-off-final'},
    @{s=1460; kind='cmd';   id=33669; name='prompt-disable-final'},
    @{s=1500; kind='close'; name='ensure-close-prompt'}
) | Sort-Object { $_.s }
$nextAction = 0

$powerStart = [SoakNative]::Power()
Write-Event 'start' ("DurationSec={0} SourceDir={1} power={2} cpus={3} configModules=monitor:true,prompt_library:true,advanced_sensors:true hotkey=Ctrl+Shift+P" -f $DurationSec, $SourceDir, $powerStart, [Environment]::ProcessorCount)

$hostProc = Start-Process -FilePath (Join-Path $run 'TrafficMonitor.exe') -WorkingDirectory $run -WindowStyle Hidden -PassThru
Write-Event 'host-start' "pid=$($hostProc.Id)"
$mainHwnd = [IntPtr]::Zero
$prevCpu = @{}
$seen = @{}
$pidNames = @{}
$ticks = 0
$lastTickAt = $sw.Elapsed.TotalSeconds
$snapStartDone = $false
$snapEndDone = $false
$lastFlush = 0
$finalized = $false

while ($sw.Elapsed.TotalSeconds -lt $DurationSec) {
    $nowSec = $sw.Elapsed.TotalSeconds
    if ($mainHwnd -eq [IntPtr]::Zero -and $hostProc -and -not $hostProc.HasExited) {
        try { $mainHwnd = [SoakNative]::FindMainWindow($hostProc.Id) } catch {}
    }
    if (-not $snapStartDone -and $nowSec -ge $WarmupSec) {
        $snapStartDone = $true
        $out = Join-Path $OutDir 'snapshot-start.json'
        & pwsh -NoProfile -File (Join-Path $root 'tests\qa\Get-TaskbarSnapshot.ps1') -OutJson $out -ProcessName TrafficMonitor *> (Join-Path $OutDir 'snapshot-start.stdout.txt')
        Write-Event 'snapshot-start' ("exit={0} exists={1}" -f $LASTEXITCODE, (Test-Path -LiteralPath $out))
    }
    $dt = $nowSec - $lastTickAt; $lastTickAt = $nowSec
    if ($dt -le 0) { $dt = 1 }
    # actions due
    while ($nextAction -lt $actions.Count -and $nowSec -ge $actions[$nextAction].s) {
        $a = $actions[$nextAction]; $nextAction++
        if ($a.kind -eq 'cmd') {
            if ($mainHwnd -eq [IntPtr]::Zero -or -not [SoakNative]::IsWindow($mainHwnd)) {
                if ($hostProc -and -not $hostProc.HasExited) { try { $mainHwnd = [SoakNative]::FindMainWindow($hostProc.Id) } catch {} }
            }
            $ok = $false
            if ($mainHwnd -ne [IntPtr]::Zero) { $ok = [SoakNative]::PostMessageW($mainHwnd, 0x0111, [IntPtr]$a.id, [IntPtr]::Zero) }
            Write-Event 'action' ("{0} cmd={1} post={2} mainHwnd=0x{3:X}" -f $a.name, $a.id, $ok, $mainHwnd.ToInt64())
        } else {
            $ph = [SoakNative]::FindPromptWindow($mainHwnd)
            $ok = $false
            if ($ph -ne [IntPtr]::Zero) { $ok = [SoakNative]::PostMessageW($ph, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }
            Write-Event 'action' ("{0} close promptHwnd=0x{1:X} post={2}" -f $a.name, $ph.ToInt64(), $ok)
        }
    }
    # sample
    $settled = $false
    try {
        foreach ($name in $procNames) {
            $procs = @(Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Join-Path $run "$name.exe") })
            foreach ($p in $procs) {
                try {
                    $pid2 = $p.Id
                    $started = ''
                    try { $started = $p.StartTime.ToString('o') } catch {}
                    if (-not $seen.ContainsKey($pid2)) {
                        $seen[$pid2] = $true
                        $pidNames[$pid2] = $name
                        Write-Event 'proc-start' "name=$name pid=$pid2"
                    }
                    $cpu = 0.0; try { $cpu = $p.TotalProcessorTime.TotalSeconds } catch {}
                    $delta = 0.0
                    if ($prevCpu.ContainsKey($pid2)) { $delta = [Math]::Max(0.0, $cpu - $prevCpu[$pid2]) }
                    $prevCpu[$pid2] = $cpu
                    $pct = $delta / $dt / [Environment]::ProcessorCount * 100.0
                    $gdi = [SoakNative]::GetGdi($pid2); $usr = [SoakNative]::GetUser($pid2)
                    $wsb = 0L; $privb = 0L; $hc = 0; $tc = 0
                    try { $wsb = $p.WorkingSet64 } catch {}
                    try { $privb = $p.PrivateMemorySize64 } catch {}
                    try { $hc = $p.HandleCount } catch {}
                    try { $tc = $p.Threads.Count } catch {}
                    $line = "{0:F1},{1},{2},{3},{4:F3},{5},{6},{7},{8},{9},{10},{11:F3},{12}" -f $nowSec, (Get-Date).ToString('o'), $name, $pid2, $pct, $wsb, $privb, $hc, $tc, $gdi, $usr, $cpu, $started
                    $csv.WriteLine($line)
                } catch {}
            }
        }
        $settled = $true
    } catch {}
    if ($ticks % 5 -eq 0) {
        foreach ($k in @($seen.Keys)) {
            if (-not (Get-Process -Id $k -ErrorAction SilentlyContinue)) {
                Write-Event 'proc-gone' "name=$($pidNames[$k]) pid=$k"
                $seen.Remove($k); $prevCpu.Remove($k)
            }
        }
    }
    $ticks++
    if ($nowSec - $lastFlush -ge 10) { $lastFlush = $nowSec; $csv.Flush() }
    if ($sw.Elapsed.TotalSeconds -ge $DurationSec - 5 -and -not $snapEndDone) {
        $snapEndDone = $true
        $out = Join-Path $OutDir 'snapshot-end.json'
        & pwsh -NoProfile -File (Join-Path $root 'tests\qa\Get-TaskbarSnapshot.ps1') -OutJson $out -ProcessName TrafficMonitor *> (Join-Path $OutDir 'snapshot-end.stdout.txt')
        Write-Event 'snapshot-end' ("exit={0} exists={1}" -f $LASTEXITCODE, (Test-Path -LiteralPath $out))
    }
    $sleepMs = 1000 - [int](($sw.Elapsed.TotalSeconds - $nowSec) * 1000)
    if ($sleepMs -gt 0) { Start-Sleep -Milliseconds ([Math]::Min($sleepMs, 1000)) }
    if ($sw.Elapsed.TotalSeconds -ge $DurationSec) { break }
}

# wrap-up: ensure prompt window closed, record final state, stop test processes
$ph = [SoakNative]::FindPromptWindow($mainHwnd)
if ($ph -ne [IntPtr]::Zero) {
    [void][SoakNative]::PostMessageW($ph, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 1500
    Write-Event 'cleanup' ("closed prompt window hwnd=0x{0:X}" -f $ph.ToInt64())
}
$taskWnd = [SoakNative]::FindShellChildByTitle('TrafficMonitorTaskbarWindow')
$finalState = "taskbarWindow=0x{0:X} rect={1}" -f $taskWnd.ToInt64(), [SoakNative]::RectOf($taskWnd)
Write-Event 'final-state' $finalState
foreach ($n in $procNames) {
    $left = @(Get-Process -Name $n -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Join-Path $run "$n.exe") })
    foreach ($lp in $left) {
        try { $lp.Kill(); Write-Event 'cleanup-stop' "name=$n pid=$($lp.Id)" } catch {}
    }
}
Start-Sleep -Milliseconds 800
$powerEnd = [SoakNative]::Power()
$leftAfter = @(Get-Process | Where-Object { $_.ProcessName -in $procNames } | ForEach-Object { "$($_.ProcessName)#$($_.Id)" })
Write-Event 'end' ("power={0} leftovers={1} ticks={2} samplesRows={3}" -f $powerEnd, $leftAfter.Count, $ticks, $ticks)
$csv.Close()
$rowCount = (Get-Content -LiteralPath $samplesCsv -Encoding UTF8 | Measure-Object -Line).Lines - 1
$summary = [ordered]@{
    completed = $true
    durationSec = $DurationSec
    startedAt = (Get-Date).ToString('o')
    sourceDir = $SourceDir
    configModules = @{ monitor_enabled = $true; prompt_library_enabled = $true; advanced_sensors_enabled = $true; prompt_library_hotkey = 'Ctrl+Shift+P' }
    powerStart = $powerStart
    powerEnd = $powerEnd
    procNames = $procNames
    tickCount = $ticks
    sampleRows = $rowCount
    actionsPlanned = $actions.Count
    actionsExecuted = $nextAction
    snapshots = @{ start = (Test-Path -LiteralPath (Join-Path $OutDir 'snapshot-start.json')); end = (Test-Path -LiteralPath (Join-Path $OutDir 'snapshot-end.json')) }
    finalTaskbarState = $finalState
    leftovers = $leftAfter
    command = "pwsh -NoProfile -File tests\qa\Run-SoakTest.ps1 -DurationMin $DurationMin"
}
[IO.File]::WriteAllText($summaryJson, ($summary | ConvertTo-Json -Depth 5), $utf8)
Write-Host "SOAK DONE rows=$rowCount ticks=$ticks actions=$nextAction/$($actions.Count)"
