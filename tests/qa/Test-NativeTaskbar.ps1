#Requires -Version 7
# Exercise a portable copy. Never terminate or configure pre-existing processes.
param([Parameter(Mandatory)][string]$Runtime,[Parameter(Mandatory)][string]$Output,
      [ValidateRange(1,3600)][int]$Seconds=12,
      [ValidateSet('Compact','Baseline','DefaultMetrics')][string]$Profile='Compact',
      [ValidateRange(3,600)][int]$Warmup=3,
      [switch]$MeasureGeometry)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbObserve {
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hwnd,uint message,IntPtr w,IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeoutW(IntPtr hwnd,uint message,IntPtr w,IntPtr l,uint flags,uint timeout,out IntPtr reply);
    public static IntPtr Find(string cls) {return FindWindowW(cls,null);}
    public static bool Own(IntPtr hwnd,int pid) {
        uint owner;
        return hwnd!=IntPtr.Zero && GetWindowThreadProcessId(hwnd,out owner)!=0 && owner == pid;
    }
    public static IntPtr Bar(IntPtr shell, int pid) {
        IntPtr child=IntPtr.Zero;
        while ((child=FindWindowExW(shell,child,"#32770","TrafficMonitorTaskbarWindow")) != IntPtr.Zero) {
            if (Own(child,pid)) return child;
        }
        return IntPtr.Zero;
    }
    public static bool SafeCommand(IntPtr hwnd,int pid,int command) {
        IntPtr result;
        return Own(hwnd,pid) && SendMessageTimeoutW(hwnd,0x111,(IntPtr)command,IntPtr.Zero,1,3000,out result)!=IntPtr.Zero;
    }
    public static bool IntersectsAnotherBar(IntPtr tray, IntPtr ours) {
        RECT a,b;
        if (!GetWindowRect(ours,out a)) return true;
        IntPtr other=IntPtr.Zero;
        while ((other=FindWindowExW(tray,other,"#32770","TrafficMonitorTaskbarWindow")) != IntPtr.Zero) {
            if (other==ours || !IsWindowVisible(other) || !GetWindowRect(other,out b)) continue;
            if (b.left<a.right && b.right>a.left && b.top<a.bottom && b.bottom>a.top) return true;
        }
        return false;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr mode);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls,string title);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr parent,IntPtr after,string cls,string title);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h,uint mode);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd,out RECT r);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT pt);
    [DllImport("kernel32.dll")] public static extern bool GetProcessIoCounters(IntPtr h, out IO io);
    [DllImport("kernel32.dll")] public static extern bool GetSystemPowerStatus(out POWER state);
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr h,uint f);
    public struct POWER { public byte AC,flags,percentage,state; public uint seconds,full; }
    public struct IO { public ulong reads,writes,other,rBytes,wBytes,otherBytes; }
    public struct RECT { public int left,top,right,bottom; public override string ToString() { return left+","+top+".."+right+","+bottom; } }
    public struct POINT { public int x,y; }
    [DllImport("user32.dll")] public static extern int GetWindowLongW(IntPtr h, int index);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder name, int cap);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetLayeredWindowAttributes(IntPtr h, out uint key, out byte alpha, out uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("shell32.dll")] public static extern int SHQueryUserNotificationState(out int state);
    public static string DesktopState(IntPtr tray,IntPtr bar) {
        int state;
        SHQueryUserNotificationState(out state);
        RECT bounds; GetWindowRect(tray,out bounds);
        int trayPoints=0, forePoints=0, none=0;
        for (int x=1;x<50;x++) {
            var h=WindowFromPoint(new POINT{x=bounds.left+x*(bounds.right-bounds.left)/50,y=(bounds.top+bounds.bottom)/2});
            if(h==IntPtr.Zero) none++;
            else if(GetAncestor(h,2)==tray)trayPoints++;
            else if(GetAncestor(h,2)==GetForegroundWindow())forePoints++;
        }
        int otherPoints=-1;
        for(var peer=FindWindowExW(tray,IntPtr.Zero,"#32770","TrafficMonitorTaskbarWindow");peer!=IntPtr.Zero;
            peer=FindWindowExW(tray,peer,"#32770","TrafficMonitorTaskbarWindow"))
            if(peer!=bar && IsWindowVisible(peer))otherPoints=HitCount(peer);
        return "shellState="+state+" trayPoints="+trayPoints+"/49 foreground="+forePoints+" noTarget="+none+
            " existingMonitor="+otherPoints+"/27";
    }
    public static string Diagnostic(IntPtr tray, IntPtr bar) {
        var r=new RECT(); GetWindowRect(bar,out r);
        var hit=WindowFromPoint(new POINT{x=(r.left+r.right)/2,y=(r.top+r.bottom)/2});
        var cls=new System.Text.StringBuilder(128);
        if(GetAncestor(hit,2)==tray) GetClassNameW(hit,cls,cls.Capacity); else cls.Append("other-root");
        uint flags, key; byte alpha;
        bool keyed=GetLayeredWindowAttributes(bar,out key,out alpha,out flags);
        int before=0;
        for(var child=GetWindow(bar,3);child!=IntPtr.Zero && before<128;child=GetWindow(child,3))before++;
        return "enabled="+IsWindowEnabled(bar)+" middle="+cls+" style="+GetWindowLongW(bar,-16).ToString("X")+
               " ex="+GetWindowLongW(bar,-20).ToString("X")+" layered="+keyed+" key="+key+" alpha="+alpha+
               " flags="+flags+" siblingsAbove="+before;
    }
    public static string Geometry(IntPtr h) { RECT r; return GetWindowRect(h,out r)?r.ToString():"unknown"; }
    public static int ClientPoints(IntPtr h,int pid) {
        if(!Own(h,pid))return 0;
        RECT r; if(!GetWindowRect(h,out r)) return 0;
        int count=0;
        for(int i=1;i<=9;i++) for(int j=1;j<=3;j++) {
            int x=r.left+i*(r.right-r.left)/10, y=r.top+j*(r.bottom-r.top)/4;
            IntPtr reply;
            if(SendMessageTimeoutW(h,0x84,IntPtr.Zero,(IntPtr)((x&65535)|((y&65535)<<16)),2,500,out reply)!=IntPtr.Zero && reply==(IntPtr)1)count++;
        }
        return count;
    }
    public static int HitCount(IntPtr h) {
        RECT r; if(!GetWindowRect(h,out r)) return 0;
        int count=0;
        for(int i=1;i<=9;i++) for(int j=1;j<=3;j++) {
            var p=new POINT{x=r.left+i*(r.right-r.left)/10, y=r.top+j*(r.bottom-r.top)/4};
            if(WindowFromPoint(p)==h) count++;
        }
        return count;
    }
}
'@

$src=(Resolve-Path -LiteralPath $Runtime).Path
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) {throw 'Use a new test output folder'}
if ($root.StartsWith([IO.Path]::GetTempPath(),[StringComparison]::OrdinalIgnoreCase)) {throw 'Portable mode requires a non-Temp path'}
$cls='TrafficMonitor_TaskBarPlusPlus'
if ([TbObserve]::Find($cls) -ne [IntPtr]::Zero) {throw 'A TaskBarPlusPlus instance is already in use'}
$run=Join-Path $root 'run'
New-Item -ItemType Directory -Path $run | Out-Null
foreach ($name in 'TrafficMonitor.exe','TrafficMonitorSensors.exe') {
    Copy-Item -LiteralPath (Join-Path $src $name) -Destination $run
}
Set-Content -LiteralPath (Join-Path $run 'global_cfg.ini') -Encoding utf8 -Value "[config]`nportable_mode = true"
$cfg=Join-Path $run 'config.ini'
if ($Profile -eq 'Baseline') {
    $baseline = Join-Path $PSScriptRoot 'baseline-config.ini'
    Copy-Item -LiteralPath $baseline -Destination $cfg
} elseif ($Profile -eq 'DefaultMetrics') {
    # Never bind a global hotkey on the interactive desktop during the test.
    $template = Get-Content -LiteralPath (Join-Path $src 'default_config.ini') -Raw
    $template = $template -replace '(?m)^prompt_library_enabled = true','prompt_library_enabled = false'
    $template = $template -replace '(?m)^click_opens_prompts = true','click_opens_prompts = false'
    if ($template -match '(?m)^(gpu_counters_enabled|hwinfo_shared_enabled|advanced_sensors_enabled|prompt_library_enabled)\s*=\s*true') {
        throw 'Default profile enables unrelated providers or global inputs'
    }
    Set-Content -LiteralPath $cfg -Encoding utf8 -Value $template
} else {
Set-Content -LiteralPath $cfg -Encoding utf8 -Value @'
[general]
monitor_time_span = 1000
check_update_when_start = false
show_notify_icon = true
[config]
hide_main_window = true
show_task_bar_wnd = true
[task_bar]
tbar_display_item = 15
task_bar_wnd_on_left = true
horizontal_arrange = false
taskbar_layout_engine = true
disable_d2d = true
[modules]
monitor_enabled = true
prompt_library_enabled = false
advanced_sensors_enabled = false
gpu_counters_enabled = false
hwinfo_shared_enabled = false
[other]
no_multistart_warning = true
'@
}
"profile=$Profile warmup=$Warmup measurement=$Seconds config=$((Get-FileHash -LiteralPath $cfg).Hash)"
$old=[TbObserve]::SetThreadDpiAwarenessContext([IntPtr](-4))
$main=$null
$hwnd=[IntPtr]::Zero
$exe=Join-Path $run 'TrafficMonitor.exe'
"SHA256=$((Get-FileHash -LiteralPath $exe).Hash)"
function Wait-TestBar {
    $deadline=[DateTime]::UtcNow.AddSeconds(8)
    do {
        if ($main.HasExited) {throw "Early exit=$($main.ExitCode)"}
        $child=[TbObserve]::Bar($tray,$main.Id)
        if ($child -ne [IntPtr]::Zero -and [TbObserve]::IsWindowVisible($child)) {return $child}
        Start-Sleep -Milliseconds 100
    } while([DateTime]::UtcNow -lt $deadline)
    throw 'No visible candidate taskbar child'
}
function Test-Placement {
if (@(Get-CimInstance -ClassName Win32_Process -Filter "ParentProcessId = $($main.Id)" -ErrorAction Stop).Count) {
    throw 'Basic monitoring started a child process. Aggregate before comparing.'
}
$names = @($main.Modules | ForEach-Object { $_.ModuleName.ToLowerInvariant() })
if (!$names.Count) { throw 'Cannot inspect the test process modules' }
$vendor = @($names | Where-Object {$_ -match '^(nvml|nvapi(64)?|nvcuda|nvwgf2umx|nvd3dumx|openhardwaremonitorapi|librehardwaremonitorlib)\.dll$'})
$extra = @($names | Where-Object {$_ -match '^(coreclr|clr|webview2loader|libcef|chrome|winsqlite3)\.dll$'})
"modules=$($names.Count) selectedGpuModules=$($vendor.Count) selectedRuntimeModules=$($extra.Count)"
if ($vendor.Count) {"observed vendor modules: $($vendor -join ',')"}
if ($extra.Count) {"observed general runtime modules: $($extra -join ',')"}
$power = [TbObserve+POWER]::new()
if ([TbObserve]::GetSystemPowerStatus([ref]$power)) { "ACLineStatus=$($power.AC)" }

$tray=[TbObserve]::Find('Shell_TrayWnd')
$bar=[TbObserve]::Bar($tray,$main.Id)
[uint32]$barPid=0
[void][TbObserve]::GetWindowThreadProcessId($bar,[ref]$barPid)
if ($bar -ne [IntPtr]::Zero -and $barPid -eq $main.Id) {
    "tray=$([TbObserve]::Geometry($tray)) host=$([TbObserve]::Geometry($bar)) embedded=$([TbObserve]::GetAncestor($bar,1) -eq $tray) visible=$([TbObserve]::IsWindowVisible($bar)) WindowFromPoint=$([TbObserve]::HitCount($bar))/27"
    $r=[TbObserve+RECT]::new()
    [void][TbObserve]::GetWindowRect($bar,[ref]$r)
    $pane=[System.Windows.Automation.AutomationElement]::FromHandle($tray)
    $buttons=$pane.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::ControlTypeProperty,[System.Windows.Automation.ControlType]::Button))
    $overlap=0
    $visible=0
    foreach ($element in $buttons) {
        $cur=$element.Current
        if ($cur.IsOffscreen -or $cur.ProcessId -eq $main.Id) { continue }
        $b=$cur.BoundingRectangle
        if ($b.IsEmpty) {continue}
        $visible++
        if ($b.Left -lt $r.right -and $b.Right -gt $r.left -and $b.Top -lt $r.bottom -and $b.Bottom -gt $r.top) { $overlap++ }
    }
    "UIA visible other buttons=$visible intersecting=$overlap"
    if ($overlap -or [TbObserve]::IntersectsAnotherBar($tray,$bar)) { throw 'Failed: overlap' }
    $hits=[TbObserve]::HitCount($bar)
    $shown=[TbObserve]::IsWindowVisible($bar)
    "after UIA visibility=$shown hits=$hits geometry=$([TbObserve]::Geometry($bar))"
    [TbObserve]::Diagnostic($tray,$bar)
    [TbObserve]::DesktopState($tray,$bar)
    $clients=[TbObserve]::ClientPoints($bar,$main.Id)
    "direct WM_NCHITTEST HTCLIENT=$clients/27"
    if (!$shown -or $clients -ne 27 -or (!$MeasureGeometry -and $hits -ne 27) -or [TbObserve]::GetAncestor($bar,1) -ne $tray) {
        foreach ($n in 1..5) {
            Start-Sleep -Milliseconds 400
            "diagnostic $n hits=$([TbObserve]::HitCount($bar)) $([TbObserve]::Diagnostic($tray,$bar))"
        }
        throw 'Failed: missing native child or incomplete point hit testing'
    }
} else { throw 'Host child missing on primary taskbar' }

}
try {
    $tray=[TbObserve]::Find('Shell_TrayWnd')
    if ($tray -eq [IntPtr]::Zero) {throw 'Explorer is unavailable'}
    $main=Start-Process -FilePath $exe -WorkingDirectory $run -WindowStyle Hidden -PassThru
    Start-Sleep -Seconds $Warmup
    $hwnd=[TbObserve]::Find($cls)
    if (![TbObserve]::Own($hwnd,$main.Id)) {throw 'No test controller'}
    $bar=Wait-TestBar
    Test-Placement
    $ticks=[Diagnostics.Stopwatch]::StartNew()
    $rows=foreach ($i in 0..$Seconds) {
        $main.Refresh()
        if (![TbObserve]::IsWindowVisible($bar) -or ![TbObserve]::Own($bar,$main.Id) -or
            [TbObserve]::GetAncestor($bar,1) -ne $tray) {throw "Intermittent loss at second $i"}
        $io=[TbObserve+IO]::new()
        [void][TbObserve]::GetProcessIoCounters($main.Handle,[ref]$io)
        [pscustomobject]@{t=$ticks.Elapsed.TotalSeconds;cpu=$main.TotalProcessorTime.TotalSeconds;
            ws_MiB=$main.WorkingSet64/1MB;private_MiB=$main.PrivateMemorySize64/1MB;handles=$main.HandleCount;
            threads=$main.Threads.Count;gdi=[TbObserve]::GetGuiResources($main.Handle,0);user=[TbObserve]::GetGuiResources($main.Handle,1);
            reads=$io.reads;writes=$io.writes;geometry=[TbObserve]::Geometry($bar)}
        if ($i -lt $Seconds) {Start-Sleep -Seconds 1}
    }
    $rows | Export-Csv -LiteralPath (Join-Path $root 'steady.csv') -NoTypeInformation
    $cpu=100*($rows[-1].cpu-$rows[0].cpu)/($rows[-1].t-$rows[0].t)/[Environment]::ProcessorCount
    "cpuMachine=$([Math]::Round($cpu,4))% privateMiB=$([Math]::Round($rows[-1].private_MiB,2)) wsMiB=$([Math]::Round($rows[-1].ws_MiB,2)) handles=$($rows[0].handles)..$($rows[-1].handles) threads=$($rows[-1].threads)"
    Test-Placement
    foreach ($iteration in 1..5) {
        if (![TbObserve]::SafeCommand($bar,$main.Id,33666)) {throw 'Bar command failed'}
        Start-Sleep -Milliseconds 600
        if ([TbObserve]::Bar($tray,$main.Id) -ne [IntPtr]::Zero) {throw 'Paused taskbar child still present'}
        if (![TbObserve]::SafeCommand($hwnd,$main.Id,33666)) {throw 'Resume failed'}
        $bar=Wait-TestBar
        "Reattached cycle $iteration at $([TbObserve]::Geometry($bar))"
    }
    Start-Sleep -Seconds 1
    Test-Placement
} finally {
    [void][TbObserve]::SetThreadDpiAwarenessContext($old)
    if ($main -and !$main.HasExited) {
        if ([TbObserve]::Own($hwnd,$main.Id)) { [void][TbObserve]::PostMessageW($hwnd,0x10,0,0) }
        if (!$main.WaitForExit(8000)) {
            $main.Kill()
            throw 'Test process cleanup needed forced stop'
        }
        "test exit=$($main.ExitCode)"
    }
}
if (!(Select-String -LiteralPath $cfg -Pattern 'monitor_enabled = true' -Quiet)) {throw 'Switch persistence failed'}
if ($MeasureGeometry) {
    'Measured geometry, direct client response and controller lifecycle. Desktop pointer acceptance NOT assessed.'
} else {
    'PASS: native geometry, desktop point hit tests and controller lifecycle'
}
