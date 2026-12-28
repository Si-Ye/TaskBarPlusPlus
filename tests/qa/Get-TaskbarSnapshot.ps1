#Requires -Version 7
<#
.SYNOPSIS
  采集任务栏窗口层级与 UI Automation 几何快照，输出 JSON。
.DESCRIPTION
  记录 Shell_TrayWnd 及其全部子窗的 class / hwnd / pid / 屏幕矩形 / 可见性 / 样式，
  TrafficMonitor 进程的所有窗口（含嵌入任务栏后的父窗与相对位置），以及任务栏 UIA 树中
  有名称或 AutomationId 的元素的控件类型、名称、AutomationId 与矩形。
  只读操作；输出用于基线证据、几何回归与 Explorer 重启后比对。
#>
param(
    [Parameter(Mandatory)][string]$OutJson,
    [string]$ProcessName = 'TrafficMonitor',
    [int]$MaxUiaElements = 250,
    [switch]$SkipUia
)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class WinSnap
{
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr hParent, EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr hWnd, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr hWnd, uint cmd);
    [DllImport("user32.dll")] public static extern uint GetDpiForSystem();
    [DllImport("user32.dll", SetLastError = true)] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    public static bool MakeDpiAware() { return SetProcessDpiAwarenessContext(new IntPtr(-4)); }
    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")] public static extern IntPtr GetWindowLongPtr(IntPtr hWnd, int idx);
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);

    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public class WinInfo
    {
        public string hwnd; public string parent; public string owner; public string cls; public string title; public uint pid;
        public int x, y, w, h; public bool visible; public string style; public string exStyle;
    }

    static WinInfo Make(IntPtr h)
    {
        var sb = new StringBuilder(256); GetClassName(h, sb, 256);
        var tb = new StringBuilder(512); GetWindowText(h, tb, 512);
        uint pid; GetWindowThreadProcessId(h, out pid);
        RECT r; GetWindowRect(h, out r);
        long style = GetWindowLongPtr(h, -16).ToInt64();
        long ex = GetWindowLongPtr(h, -20).ToInt64();
        return new WinInfo {
            hwnd = "0x" + h.ToInt64().ToString("X"),
            // GetAncestor(GA_PARENT) 给出真实父窗；GetParent 对顶层有主窗的窗口返回 owner
            parent = "0x" + GetAncestor(h, 1).ToInt64().ToString("X"),
            owner = "0x" + GetWindow(h, 4).ToInt64().ToString("X"),
            cls = sb.ToString(), title = tb.ToString() == "TrafficMonitorTaskbarWindow" ? tb.ToString() : "", pid = pid,
            x = r.Left, y = r.Top, w = r.Right - r.Left, h = r.Bottom - r.Top,
            visible = IsWindowVisible(h),
            style = "0x" + ((uint)style).ToString("X8"), exStyle = "0x" + ((uint)ex).ToString("X8")
        };
    }

    public static List<WinInfo> TaskbarTree(string trayClass)
    {
        var list = new List<WinInfo>();
        IntPtr tray = FindWindow(trayClass, null);
        if (tray == IntPtr.Zero) return list;
        list.Add(Make(tray));
        EnumChildWindows(tray, (h, l) => { list.Add(Make(h)); return true; }, IntPtr.Zero);
        return list;
    }

    public static List<WinInfo> WindowsOfPids(int[] pids)
    {
        var set = new HashSet<uint>();
        foreach (var p in pids) set.Add((uint)p);
        var list = new List<WinInfo>();
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (set.Contains(pid)) list.Add(Make(h));
            return true;
        }, IntPtr.Zero);
        return list;
    }

    public static uint SystemDpi() { return GetDpiForSystem(); }
}
'@

$outJson = [IO.Path]::GetFullPath($OutJson)
New-Item -ItemType Directory -Force -Path (Split-Path $outJson -Parent) | Out-Null
$dpiSet = [WinSnap]::MakeDpiAware()
Add-Type -AssemblyName System.Windows.Forms
$procs = @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
$pids = [int[]]@($procs | ForEach-Object Id)
$tray = [WinSnap]::TaskbarTree('Shell_TrayWnd')
$ourWins = if ($pids.Count -gt 0) { [WinSnap]::WindowsOfPids($pids) } else { @() }

$uia = @()
if (-not $SkipUia) {
    try {
        Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
        $trayEl = [System.Windows.Automation.AutomationElement]::FromHandle([IntPtr][Convert]::ToInt64($tray[0].hwnd.Substring(2), 16))
        $all = $trayEl.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
        $n = 0
        foreach ($el in $all) {
            if ($n -ge $MaxUiaElements) { break }
            try {
                $name = ""
                $aid = $el.Current.AutomationId -replace '^Appid:.*', 'Appid'
                if ([string]::IsNullOrWhiteSpace($name) -and [string]::IsNullOrWhiteSpace($aid)) { continue }
                $b = $el.Current.BoundingRectangle
                if ($b.IsEmpty -or [double]::IsInfinity($b.Width)) { continue }
                $uia += [ordered]@{
                    controlType = $el.Current.ControlType.ProgrammaticName -replace '^ControlType\.', ''
                    name = $name; automationId = $aid
                    x = [int]$b.X; y = [int]$b.Y; w = [int]$b.Width; h = [int]$b.Height
                }
                $n++
            } catch { }
        }
    } catch { $uia = @([ordered]@{ error = "$($_.Exception.Message)" }) }
}

$screens = @([System.Windows.Forms.Screen]::AllScreens | ForEach-Object { [ordered]@{ device = $_.DeviceName; x = $_.Bounds.X; y = $_.Bounds.Y; w = $_.Bounds.Width; h = $_.Bounds.Height; primary = $_.Primary; working = "$($_.WorkingArea)" } })
$dpi = [WinSnap]::SystemDpi()
$snap = [ordered]@{
    capturedAt = (Get-Date).ToString('o')
    processName = $ProcessName
    pids = $pids
    note = "脚本进程显式设为 PerMonitorV2 后采集，坐标为物理像素；本机系统 DPI=$dpi。dpiAwareSet=$dpiSet"
    systemDpi = $dpi
    screens = $screens
    taskbarWindows = @($tray | ForEach-Object { [ordered]@{ hwnd = $_.hwnd; parent = $_.parent; owner = $_.owner; cls = $_.cls; title = $_.title; pid = $_.pid; x = $_.x; y = $_.y; w = $_.w; h = $_.h; visible = $_.visible; style = $_.style; exStyle = $_.exStyle } })
    processWindows = @($ourWins | ForEach-Object { [ordered]@{ hwnd = $_.hwnd; parent = $_.parent; cls = $_.cls; title = $_.title; pid = $_.pid; x = $_.x; y = $_.y; w = $_.w; h = $_.h; visible = $_.visible; style = $_.style; exStyle = $_.exStyle } })
    taskbarUia = $uia
}
$snap | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $outJson -Encoding utf8
"snapshot -> $outJson (pids=$($pids -join ','), trayWins=$($tray.Count), ourWins=$($ourWins.Count), uia=$($uia.Count))"
