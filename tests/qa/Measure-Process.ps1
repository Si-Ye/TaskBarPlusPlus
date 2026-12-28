#Requires -Version 7
<#
.SYNOPSIS
  1 Hz 采样指定进程名的全部进程实例，输出 CSV 与汇总 JSON。
.DESCRIPTION
  采集口径（整机归一化）：CPU% = ΔCPU 时间 / Δ墙钟 / 逻辑处理器数 * 100。
  记录 CPU 时间增量、工作集、私有字节、提交大小、句柄、线程、GDI/USER 对象、IO 读写字节与次数。
  适用于基线对比与候选验收，不依赖 PerformanceCounter 服务。
#>
param(
    [Parameter(Mandatory)][string]$OutCsv,
    [string]$ProcessName = 'TrafficMonitor',
    [int]$DurationSec = 60,
    [int]$WarmupSec = 0,
    [int]$IntervalMs = 1000,
    [string]$OutSummaryJson = '',
    [string]$Note = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;

public static class ProcMeter
{
    [StructLayout(LayoutKind.Sequential)]
    struct FILETIME { public uint Low; public uint High; }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct PROCESS_MEMORY_COUNTERS_EX
    {
        public uint cb; public uint PageFaultCount;
        public UIntPtr PeakWorkingSetSize; public UIntPtr WorkingSetSize;
        public UIntPtr QuotaPeakPagedPoolUsage; public UIntPtr QuotaPagedPoolUsage;
        public UIntPtr QuotaPeakNonPagedPoolUsage; public UIntPtr QuotaNonPagedPoolUsage;
        public UIntPtr PagefileUsage; public UIntPtr PeakPagefileUsage;
        public UIntPtr PrivateUsage;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct IO_COUNTERS
    {
        public ulong ReadOperationCount; public ulong WriteOperationCount; public ulong OtherOperationCount;
        public ulong ReadTransferCount; public ulong WriteTransferCount; public ulong OtherTransferCount;
    }

    [DllImport("kernel32.dll", SetLastError = true)] static extern bool GetProcessTimes(IntPtr h, out FILETIME c, out FILETIME e, out FILETIME k, out FILETIME u);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool GetProcessIoCounters(IntPtr h, out IO_COUNTERS io);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool GetProcessHandleCount(IntPtr h, out uint count);
    [DllImport("psapi.dll", SetLastError = true)] static extern bool GetProcessMemoryInfo(IntPtr h, out PROCESS_MEMORY_COUNTERS_EX pmc, uint cb);
    [DllImport("user32.dll", SetLastError = true)] static extern uint GetGuiResources(IntPtr h, uint flags);

    static double ToDouble(FILETIME t) { return ((ulong)t.High << 32 | t.Low) / 10000000.0; }
    static bool IsAlive(Process p) { try { return !p.HasExited; } catch { return false; } }

    public static string SnapshotCsvHeader()
    {
        return "timestamp,pid,alive,cpuTotalSec,cpuDeltaSec,cpuPctMachine,workingSetBytes,privateBytes,commitBytes,handleCount,threadCount,gdiObjects,userObjects,ioReadOps,ioWriteOps,ioOtherOps,ioReadBytes,ioWriteBytes,ioOtherBytes,procStartTime";
    }

    public class Row
    {
        public string timestamp; public int pid; public bool alive;
        public double cpuTotalSec; public double cpuDeltaSec; public double cpuPctMachine;
        public long workingSetBytes; public long privateBytes; public long commitBytes;
        public uint handleCount; public int threadCount; public uint gdiObjects; public uint userObjects;
        public ulong ioReadOps; public ulong ioWriteOps; public ulong ioOtherOps;
        public ulong ioReadBytes; public ulong ioWriteBytes; public ulong ioOtherBytes;
        public string procStartTime;
        public string ToCsv()
        {
            return string.Join(",", new string[] {
                timestamp, pid.ToString(), alive ? "1" : "0",
                cpuTotalSec.ToString("F3"), cpuDeltaSec.ToString("F3"), cpuPctMachine.ToString("F3"),
                workingSetBytes.ToString(), privateBytes.ToString(), commitBytes.ToString(),
                handleCount.ToString(), threadCount.ToString(), gdiObjects.ToString(), userObjects.ToString(),
                ioReadOps.ToString(), ioWriteOps.ToString(), ioOtherOps.ToString(),
                ioReadBytes.ToString(), ioWriteBytes.ToString(), ioOtherBytes.ToString(), procStartTime });
        }
    }

    static readonly Dictionary<int, double> lastCpu = new Dictionary<int, double>();
    static readonly Dictionary<int, long> lastTick = new Dictionary<int, long>();
    static readonly List<int> seenPids = new List<int>();

    public static List<int> SeenPids { get { return seenPids; } }

    public static List<Row> Sample(string processName)
    {
        var rows = new List<Row>();
        long tick = Stopwatch.GetTimestamp();
        long freq = Stopwatch.Frequency;
        foreach (var p in Process.GetProcessesByName(processName))
        {
            var row = new Row();
            row.timestamp = DateTime.Now.ToString("yyyy-MM-ddTHH:mm:ss.fff");
            row.pid = p.Id;
            row.alive = IsAlive(p);
            try { row.threadCount = p.Threads.Count; } catch { row.threadCount = -1; }
            try { row.procStartTime = p.StartTime.ToString("yyyy-MM-ddTHH:mm:ss"); } catch { row.procStartTime = ""; }
            try { row.workingSetBytes = p.WorkingSet64; } catch { }
            try { row.privateBytes = p.PrivateMemorySize64; } catch { }
            IntPtr h = p.Handle;
            FILETIME c, e, k, u; IO_COUNTERS io; uint hc = 0; PROCESS_MEMORY_COUNTERS_EX pmc;
            pmc = new PROCESS_MEMORY_COUNTERS_EX(); pmc.cb = (uint)Marshal.SizeOf(typeof(PROCESS_MEMORY_COUNTERS_EX));
            if (GetProcessTimes(h, out c, out e, out k, out u))
                row.cpuTotalSec = ToDouble(k) + ToDouble(u);
            if (GetProcessIoCounters(h, out io))
            {
                row.ioReadOps = io.ReadOperationCount; row.ioWriteOps = io.WriteOperationCount; row.ioOtherOps = io.OtherOperationCount;
                row.ioReadBytes = io.ReadTransferCount; row.ioWriteBytes = io.WriteTransferCount; row.ioOtherBytes = io.OtherTransferCount;
            }
            if (GetProcessHandleCount(h, out hc)) row.handleCount = hc;
            if (GetProcessMemoryInfo(h, out pmc, pmc.cb))
            {
                row.workingSetBytes = (long)pmc.WorkingSetSize.ToUInt64();
                row.privateBytes = (long)pmc.PrivateUsage.ToUInt64();
                row.commitBytes = (long)pmc.PagefileUsage.ToUInt64();
            }
            row.gdiObjects = GetGuiResources(h, 0);
            row.userObjects = GetGuiResources(h, 1);
            if (lastCpu.ContainsKey(p.Id) && lastTick.ContainsKey(p.Id))
            {
                row.cpuDeltaSec = row.cpuTotalSec - lastCpu[p.Id];
                double dt = (tick - lastTick[p.Id]) / (double)freq;
                row.cpuPctMachine = dt > 0 ? row.cpuDeltaSec / dt / Environment.ProcessorCount * 100.0 : 0;
            }
            lastCpu[p.Id] = row.cpuTotalSec;
            lastTick[p.Id] = tick;
            if (!seenPids.Contains(p.Id)) seenPids.Add(p.Id);
            rows.Add(row);
        }
        return rows;
    }
}
'@

$outCsv = [IO.Path]::GetFullPath($OutCsv)
$dir = Split-Path $outCsv -Parent
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$logical = [Environment]::ProcessorCount
$started = Get-Date
$allRows = [System.Collections.Generic.List[object]]::new()
$seen = [System.Collections.Generic.List[int]]::new()

function Get-Snapshot {
    $rows = [ProcMeter]::Sample($ProcessName)
    foreach ($r in $rows) { if ($seen -notcontains $r.pid) { [void]$seen.Add($r.pid) } }
    return $rows
}

# 预热段不写 CSV，只建立 CPU 基线
$warmEnd = (Get-Date).AddSeconds($WarmupSec)
while ((Get-Date) -lt $warmEnd) {
    [void](Get-Snapshot)
    Start-Sleep -Milliseconds $IntervalMs
}

$csv = [System.Text.StringBuilder]::new()
[void]$csv.AppendLine([ProcMeter]::SnapshotCsvHeader())
$end = (Get-Date).AddSeconds($DurationSec)
$sampleCount = 0
while ((Get-Date) -lt $end) {
    $loopStart = Get-Date
    $rows = Get-Snapshot
    $sampleCount++
    # 汇总行里同时记录一次多实例合计
    foreach ($r in $rows) { [void]$csv.AppendLine($r.ToCsv()) }
    $elapsed = ((Get-Date) - $loopStart).TotalMilliseconds
    if ($elapsed -lt $IntervalMs) { Start-Sleep -Milliseconds ([int]($IntervalMs - $elapsed)) }
}
[IO.File]::WriteAllText($outCsv, $csv.ToString(), [Text.UTF8Encoding]::new($false))
$finished = Get-Date

# 汇总：按 PID 聚合（只统计样本数 >= 3 的实例）
$data = Import-Csv -LiteralPath $outCsv
$pids = @($data | Select-Object -ExpandProperty pid -Unique)
$perPid = @()
foreach ($pidItem in $pids) {
    $rows = @($data | Where-Object { $_.pid -eq $pidItem -and $_.alive -eq '1' })
    if ($rows.Count -lt 3) { continue }
    $cpu = @($rows | Select-Object -Skip 1 | ForEach-Object { [double]$_.cpuPctMachine })
    $priv = @($rows | ForEach-Object { [long]$_.privateBytes })
    $ws = @($rows | ForEach-Object { [long]$_.workingSetBytes })
    $handles = @($rows | ForEach-Object { [int]$_.handleCount })
    $threads = @($rows | ForEach-Object { [int]$_.threadCount })
    $gdi = @($rows | ForEach-Object { [int]$_.gdiObjects })
    $user = @($rows | ForEach-Object { [int]$_.userObjects })
    $ioR = @($rows | ForEach-Object { [long]$_.ioReadBytes }); $ioW = @($rows | ForEach-Object { [long]$_.ioWriteBytes })
    function Stats([double[]]$v) {
        if ($v.Count -eq 0) { return $null }
        $s = @($v | Sort-Object)
        $med = if ($s.Count % 2 -eq 1) { $s[[int]($s.Count / 2)] } else { ($s[$s.Count / 2 - 1] + $s[$s.Count / 2]) / 2 }
        $mean = ($s | Measure-Object -Average).Average
        [ordered]@{ min = $s[0]; median = $med; mean = [math]::Round($mean, 3); p95 = $s[[math]::Min($s.Count - 1, [int][math]::Ceiling($s.Count * 0.95) - 1)]; max = $s[-1] }
    }
    $perPid += [ordered]@{
        pid               = [int]$pidItem
        samples           = $rows.Count
        procStartTime     = $rows[0].procStartTime
        cpuPctMachine     = Stats $cpu
        privateBytes      = Stats $priv
        workingSetBytes   = Stats $ws
        handleCount       = Stats $handles
        threadCount       = Stats $threads
        gdiObjects        = Stats $gdi
        userObjects       = Stats $user
        ioReadBytesTotal  = ($rows[-1].ioReadBytes -as [long]) - ($rows[0].ioReadBytes -as [long])
        ioWriteBytesTotal = ($rows[-1].ioWriteBytes -as [long]) - ($rows[0].ioWriteBytes -as [long])
    }
}
$summary = [ordered]@{
    tool          = 'tests/qa/Measure-Process.ps1'
    processName   = $ProcessName
    note          = $Note
    startedAt     = $started.ToString('o')
    finishedAt    = $finished.ToString('o')
    warmupSec     = $WarmupSec
    durationSec   = $DurationSec
    intervalMs    = $IntervalMs
    logicalCpus   = $logical
    samples       = $sampleCount
    seenPids      = @($seen)
    csvPath       = $outCsv
    perProcess    = $perPid
}
if ($OutSummaryJson) {
    $summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath ([IO.Path]::GetFullPath($OutSummaryJson)) -Encoding utf8
}
$summary | ConvertTo-Json -Depth 8
