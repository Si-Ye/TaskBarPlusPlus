#Requires -Version 7
<#
.SYNOPSIS
  任务栏项交互负载驱动：在 TrafficMonitor 任务栏窗口内以真实光标移动做往返悬停（无点击）。
.DESCRIPTION
  用于“可比交互负载”资源对比。按物理像素在任务栏项区域内沿 x 轴匀速往返移动光标（SetCursorPos，
  产生真实 WM_MOUSEMOVE/命中测试/提示），不点击、不切换前台、不修改系统设置；
  结束时恢复原始光标位置并写日志（仅几何、移动计数，不含任何窗口标题/用户内容）。
#>
param(
    [int]$Seconds = 160,
    [int]$IntervalMs = 40,
    [int]$PeriodMs = 1500,
    [string]$OutLog = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class HoverNative
{
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X; public int Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumWindowsProc cb, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);

    public static IntPtr FindTaskbarChild()
    {
        IntPtr shell = FindWindowW("Shell_TrayWnd", null);
        if (shell == IntPtr.Zero) return IntPtr.Zero;
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(shell, delegate(IntPtr h, IntPtr l)
        {
            var sb = new StringBuilder(128); GetWindowTextW(h, sb, 128);
            if (sb.ToString() == "TrafficMonitorTaskbarWindow") { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static string GetTaskbarRect(out int x, out int y, out int w, out int h, out bool isShell)
    {
        IntPtr t = FindTaskbarChild();
        isShell = t == IntPtr.Zero;
        IntPtr target = isShell ? FindWindowW("Shell_TrayWnd", null) : t;
        RECT r;
        if (target == IntPtr.Zero || !GetWindowRect(target, out r)) { x = y = w = h = 0; return "none"; }
        x = r.Left; y = r.Top; w = r.Right - r.Left; h = r.Bottom - r.Top;
        return "ok";
    }
}
'@
[void][HoverNative]::SetProcessDpiAwarenessContext([IntPtr](-4))
function Write-HoverLog([string]$line) {
    if ($OutLog) { [IO.File]::AppendAllText($OutLog, "$(Get-Date -Format 'o') $line`r`n", [Text.UTF8Encoding]::new($false)) }
    Write-Host $line
}
$orig = New-Object HoverNative+POINT
if (-not [HoverNative]::GetCursorPos([ref]$orig)) { $orig.X = 0; $orig.Y = 0 }
$sw = [Diagnostics.Stopwatch]::StartNew()
$moves = 0
$lastRectAt = -100.0
$x = 0; $y = 0; $w = 0; $h = 0; $isShell = $false
Write-HoverLog "hover-start seconds=$Seconds intervalMs=$IntervalMs periodMs=$PeriodMs orig=$($orig.X),$($orig.Y)"
try {
    while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
        if ($sw.Elapsed.TotalSeconds - $lastRectAt -ge 2.0) {
            $lastRectAt = $sw.Elapsed.TotalSeconds
            $r = [HoverNative]::GetTaskbarRect([ref]$x, [ref]$y, [ref]$w, [ref]$h, [ref]$isShell)
            if ($r -ne 'ok' -or $w -lt 40 -or $h -lt 12) { $x = 0; $y = 0; $w = 0; $h = 0 }
        }
        if ($w -lt 40) { Start-Sleep -Milliseconds 100; continue }
        $x0 = $x + 8; $x1 = $x + $w - 8
        if ($x1 -le $x0) { Start-Sleep -Milliseconds 100; continue }
        $ty = $y + [int][Math]::Round($h / 2.0)
        $phase = ($sw.Elapsed.TotalMilliseconds % $PeriodMs) / [double]$PeriodMs
        $frac = if ($phase -lt 0.5) { $phase * 2.0 } else { (1.0 - $phase) * 2.0 }
        $px = [int][Math]::Round($x0 + ($x1 - $x0) * $frac)
        if ([HoverNative]::SetCursorPos($px, $ty)) { $moves++ }
        Start-Sleep -Milliseconds $IntervalMs
    }
} finally {
    [void][HoverNative]::SetCursorPos($orig.X, $orig.Y)
    Write-HoverLog "hover-end elapsedSec=$([Math]::Round($sw.Elapsed.TotalSeconds,1)) moves=$moves rect=$x,$y,$w,$h isShell=$isShell restored=$($orig.X),$($orig.Y)"
}
