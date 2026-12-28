#Requires -Version 7
<#
.SYNOPSIS
  高级采集 helper 中途强杀后的核心存活与自动恢复实测（隔离目录）。
.DESCRIPTION
  从最终候选包复制文件到隔离目录，启用 monitor + advanced_sensors（提示词关闭），启动宿主后强杀
  TrafficMonitorSensors.exe 一次，观察宿主是否存活、是否自动重新拉起 helper（新 PID、父进程为宿主），
  最后用 WM_CLOSE 优雅退出并检查无残留。报告只含进程/时间/资源数字。
#>
param(
    [string]$SourceDir = 'dist\TaskBarPlusPlus-1.87.1-x64',
    [string]$OutDir = 'artifacts\\supp-tests\\helper-crash',
    [int]$WaitRestartSec = 25
)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class HcNative
{
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public static IntPtr FindMainWindow(uint pid)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr l)
        {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid)
            {
                var sb = new StringBuilder(128); GetClassNameW(h, sb, 128);
                if (sb.ToString().StartsWith("TrafficMonitor_")) { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@
$repo = (Get-Location).Path
$src = (Resolve-Path -LiteralPath (Join-Path $repo $SourceDir)).Path
$out = [IO.Path]::GetFullPath((Join-Path $repo $OutDir))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$run = Join-Path $out ('run-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $run | Out-Null
$utf8 = [Text.UTF8Encoding]::new($false)
$logPath = Join-Path $out 'run.log'
$script:checks = @()
function Log([string]$m) { $line = "[$(Get-Date -Format 'HH:mm:ss.fff')] $m"; [IO.File]::AppendAllText($logPath, $line + "`r`n", $utf8); Write-Host $line }
function Add-Check([string]$id, [bool]$ok, [string]$detail) { $script:checks += [pscustomobject]@{ id = $id; pass = $ok; detail = $detail }; Log "CHECK $id pass=$ok $detail" }
if (@(Get-Process -Name TrafficMonitor, TrafficMonitorSensors, PromptLibrary -ErrorAction SilentlyContinue).Count -gt 0) { throw '存在被测进程，请先结束/等待再运行' }
foreach ($f in @('TrafficMonitor.exe', 'TrafficMonitorSensors.exe', 'PromptLibrary.exe')) {
    Copy-Item -LiteralPath (Join-Path $src $f) -Destination (Join-Path $run $f) -Force
}
Copy-Item -LiteralPath (Join-Path $src 'global_cfg.ini') -Destination $run
$cfg = @'
[config]
hide_main_window = true
show_task_bar_wnd = true
[general]
check_update_when_start = false
monitor_time_span = 1000
[task_bar]
tbar_display_item = 4194319
task_bar_wnd_on_left = true
[modules]
monitor_enabled = true
prompt_library_enabled = false
advanced_sensors_enabled = true
gpu_counters_enabled = false
hwinfo_shared_enabled = false
'@
[IO.File]::WriteAllText((Join-Path $run 'config.ini'), $cfg, $utf8)
$exe = Join-Path $run 'TrafficMonitor.exe'

function Get-Procs([string]$name) { @(Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Join-Path $run "$name.exe") }) }
$hostProc = Start-Process -FilePath $exe -WorkingDirectory $run -WindowStyle Hidden -PassThru
Log "host-start pid=$($hostProc.Id)"
$t0 = Get-Date
$helper1 = $null
while (((Get-Date) - $t0).TotalSeconds -lt 20) {
    if ($hostProc.HasExited) { break }
    $helper1 = Get-Procs 'TrafficMonitorSensors' | Select-Object -First 1
    if ($helper1) { break }
    Start-Sleep -Milliseconds 200
}
Add-Check 'helper-started-initially' ([bool]$helper1 -and -not $hostProc.HasExited) "hostPid=$($hostProc.Id) helperPid=$(if($helper1){$helper1.Id}else{0})"
if (-not $helper1) { throw '初始 helper 未启动，终止测试' }
Start-Sleep -Seconds 2
$hstat = Get-Process -Id $helper1.Id -ErrorAction SilentlyContinue
if ($hstat) { Log "helper1 pid=$($helper1.Id) wsMB=$([Math]::Round($hstat.WorkingSet64/1MB,2)) threads=$($hstat.Threads.Count)" }

# 强杀 helper
$killAt = Get-Date
try { Stop-Process -Id $helper1.Id -Force -ErrorAction Stop; Log "force-killed helper pid=$($helper1.Id)" } catch { Log "kill error: $($_.Exception.Message)" }
Start-Sleep -Milliseconds 300
$hostAliveNow = -not $hostProc.HasExited
Add-Check 'host-alive-after-helper-kill' $hostAliveNow "hostExited=$($hostProc.HasExited)"
$helper2 = $null; $restartMs = -1
while (((Get-Date) - $killAt).TotalSeconds -lt $WaitRestartSec) {
    if ($hostProc.HasExited) { break }
    $cand = @(Get-Procs 'TrafficMonitorSensors' | Where-Object { $_.Id -ne $helper1.Id })
    if ($cand.Count -gt 0) { $helper2 = $cand[0]; $restartMs = [int]((Get-Date) - $killAt).TotalMilliseconds; break }
    Start-Sleep -Milliseconds 250
}
Add-Check 'helper-auto-restarted' ([bool]$helper2 -and -not $hostProc.HasExited) "newHelperPid=$(if($helper2){$helper2.Id}else{0}) restartMs=$restartMs hostExited=$($hostProc.HasExited)"
$parentOk = $false; $parentDetail = ''
if ($helper2) {
    Start-Sleep -Milliseconds 800
    try {
        $ci = Get-CimInstance Win32_Process -Filter "ProcessId=$($helper2.Id)" -ErrorAction Stop
        $parentOk = ($ci.ParentProcessId -eq $hostProc.Id)
        $parentDetail = "parentPid=$($ci.ParentProcessId) hostPid=$($hostProc.Id)"
    } catch { $parentDetail = "cim-error=$($_.Exception.Message)" }
}
Add-Check 'restarted-helper-child-of-host' $parentOk $parentDetail
if ($helper2) {
    Start-Sleep -Seconds 3
    $h2 = Get-Process -Id $helper2.Id -ErrorAction SilentlyContinue
    if ($h2) { Log "helper2 pid=$($helper2.Id) wsMB=$([Math]::Round($h2.WorkingSet64/1MB,2)) threads=$($h2.Threads.Count) handles=$($h2.HandleCount)" }
}

# 优雅关闭宿主
$mainHwnd = [HcNative]::FindMainWindow([uint32]$hostProc.Id)
$posted = $false
if ($mainHwnd -ne [IntPtr]::Zero) { $posted = [HcNative]::PostMessageW($mainHwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }
Log "wm_close posted=$posted mainHwnd=0x$($mainHwnd.ToInt64().ToString('X'))"
$exited = $hostProc.WaitForExit(10000)
if (-not $exited) { try { $hostProc.Kill() } catch {} }
Start-Sleep -Milliseconds 1500
$left = @(Get-Process -Name TrafficMonitor, TrafficMonitorSensors, PromptLibrary -ErrorAction SilentlyContinue)
$leftCount = $left.Count
Add-Check 'graceful-exit-no-leftovers' ($exited -and $leftCount -eq 0) "exitPosted=$posted exited=$exited leftover=$leftCount"

$allPass = @($script:checks | Where-Object { -not $_.pass }).Count -eq 0
$res = [ordered]@{
    at = (Get-Date).ToString('o'); hostPid = $hostProc.Id; helper1Pid = $helper1.Id; helper2Pid = if ($helper2) { $helper2.Id } else { 0 }
    restartMs = $restartMs; allPass = $allPass; checks = $script:checks
    trafficMonitorSha256 = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
}
[IO.File]::WriteAllText((Join-Path $out 'results.json'), ($res | ConvertTo-Json -Depth 6), $utf8)
$md = @()
$md += '# 高级采集 helper 强杀恢复实测'
$md += ''
$md += "- 时间：$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')；宿主 SHA256：``$($res.trafficMonitorSha256)``"
$md += "- 结论：**$(if ($allPass) { '全部通过' } else { '存在失败项' })（$(@($script:checks | Where-Object { $_.pass }).Count)/$($script:checks.Count)）**"
$md += ''
$md += '| 检查 | 结果 | 证据 |'
$md += '|---|---|---|'
foreach ($c in $script:checks) { $md += "| $($c.id) | $(if ($c.pass) { 'PASS' } else { 'FAIL' }) | $($c.detail -replace '\|','/') |" }
$md += ''
$md += '说明：隔离目录从最终候选包复制；config 启用 monitor + advanced_sensors、关闭 prompt_library；强杀仅针对本脚本启动的 helper PID；随后观察新 helper PID 自动出现且父进程为宿主；宿主经 WM_CLOSE 优雅退出后无残留。'
[IO.File]::WriteAllText((Join-Path $out 'report.md'), ($md -join "`r`n"), $utf8)
Write-Output "HELPER-CRASH allPass=$allPass checks=$(@($script:checks | Where-Object { $_.pass }).Count)/$($script:checks.Count) restartMs=$restartMs out=$out"
if (-not $allPass) { exit 1 }
