#Requires -Version 7
<#
Run private-desktop tests against a freshly unpacked and verified local release.
Pass -Runtime as the folder produced by verify_release.py. Requires Python 3, psutil,
and the synthetic plugin DLLs from build-release.ps1 -RunTests.
This never sends system input or changes the session, shell settings or power state.
#>
param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$Output,
    [ValidateRange(2,300)][int]$Seconds = 15,
    [ValidateRange(1,300)][int]$Cycles = 32,
    [ValidateRange(1,100)][int]$Stress = 16,
    [switch]$IncludePanels,
    [ValidateSet('All','WhileHostRunning','HotkeysOnly')][string]$Phase = 'All'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
$bin = (Resolve-Path -LiteralPath $Runtime).Path
$destination = [IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $destination) { throw 'Choose a new QA directory.' }
$plugins = Join-Path $root 'artifacts\plugin-validation\plugins'
$panel = Join-Path $bin 'PromptLibrary.exe'
if (!(Test-Path -LiteralPath (Join-Path $plugins 'PluginDemo.dll'))) { throw 'Run the isolated native plugin suite first.' }
New-Item -ItemType Directory -Path $destination | Out-Null

function Invoke-TbppNativeCheck {
    param([string]$Name, [string]$TestScript, [string]$Source, [string[]]$Options = @())
    $scriptPath = Join-Path $PSScriptRoot $TestScript
    $outputPath = Join-Path $destination $Name
    Write-Output "Testing $Name"
    & python -B -X utf8 $scriptPath $Source $outputPath @Options 2>&1 | Tee-Object -FilePath "$outputPath.log" | Select-Object -Last 4
    if ($LASTEXITCODE -ne 0) { throw "Failed $Name, see $outputPath.log" }
}

if ($Phase -eq 'HotkeysOnly') {
    Invoke-TbppNativeCheck 'hotkeys' 'native_hotkeys.py' $bin
    Write-Output 'PASS exclusive hotkey phase only'
    return
}
Invoke-TbppNativeCheck 'ini' 'native_config.py' $bin
Invoke-TbppNativeCheck 'instances' 'native_instance.py' $bin
if ($Phase -eq 'All') {
    Invoke-TbppNativeCheck 'hotkeys' 'native_hotkeys.py' $bin
} else {
    Write-Output 'PENDING exclusive hotkey phase. Run -Phase HotkeysOnly when the installed host is closed.'
}
foreach ($theme in 'light','dark') {
    Invoke-TbppNativeCheck "host-$theme" 'native_settings.py' $bin @('--theme',$theme)
    if ($IncludePanels) { Invoke-TbppNativeCheck "panel-$theme" 'native_panel.py' $panel @('--theme',$theme) }
}
if ($IncludePanels) {
    Invoke-TbppNativeCheck 'first-frame' 'native_first_frame.py' $panel
    Invoke-TbppNativeCheck 'conflict' 'native_conflict.py' $panel
    Invoke-TbppNativeCheck 'transfer' 'native_transfer.py' $panel
    Invoke-TbppNativeCheck 'data' 'verify_prompt_data.py' $panel
}
Invoke-TbppNativeCheck 'events' 'native_taskbar_events.py' $bin @('--cycles','10','--demand','--stall')
Invoke-TbppNativeCheck 'tray-retry' 'native_taskbar_events.py' $bin @('--cycles','0','--retry-icon')
Invoke-TbppNativeCheck 'delayed-shell' 'native_taskbar_events.py' $bin @('--cycles','0','--stall','--stable-for','2')
Invoke-TbppNativeCheck 'stalled-shell' 'native_taskbar_events.py' $bin @('--cycles','0','--stall','--stable-for','2','--no-notice')
Invoke-TbppNativeCheck 'no-bridge' 'native_taskbar_events.py' $bin @('--cycles','5','--no-bridge')
Invoke-TbppNativeCheck 'plugins' 'native_lifecycle.py' $bin @('--plugins',$plugins,'--seconds',"$Seconds")
Invoke-TbppNativeCheck 'resources' 'native_lifecycle.py' $bin @('--seconds',"$Seconds",'--cycles',"$Cycles",'--stress',"$Stress")
if ($Phase -eq 'All') { Write-Output 'PASS private desktop suite' }
else { Write-Output 'PASS nonexclusive desktop checks. Hotkeys must be verified separately.' }
