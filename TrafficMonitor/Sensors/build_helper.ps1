<#
.SYNOPSIS
    Builds TrafficMonitorSensors.exe (the on-demand sensor helper).

.DESCRIPTION
    Wraps MSBuild for TrafficMonitor/Sensors/TrafficMonitorSensors.vcxproj so the
    helper can be built without opening Visual Studio or building the whole
    TrafficMonitor solution. The project is standalone (Win32 + PDH + powrprof),
    so no MFC/ATL include paths are needed.

    Default output: Bin\<Platform>\<Configuration>\TrafficMonitorSensors.exe

.PARAMETER Configuration
    Release (default) or Debug.

.PARAMETER Platform
    x64 (default) or Win32.
#>
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [ValidateSet('x64', 'Win32')]
    [string]$Platform = 'x64'
)

$ErrorActionPreference = 'Stop'
$sensorsDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $sensorsDir '..\..')).Path
$project = Join-Path $sensorsDir 'TrafficMonitorSensors.vcxproj'

function Find-MSBuild {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $found = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' |
            Select-Object -First 1
        if ($found -and (Test-Path -LiteralPath $found.Trim())) { return $found.Trim() }
    }
    $fallback = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\amd64\MSBuild.exe'
    if (Test-Path -LiteralPath $fallback) { return $fallback }
    throw 'MSBuild.exe not found; install Visual Studio Build Tools with the C++ toolset and MSBuild.'
}

$msbuild = Find-MSBuild
Write-Host "Building TrafficMonitorSensors ($Configuration|$Platform)..."
& $msbuild $project "/p:Configuration=$Configuration" "/p:Platform=$Platform" /m /nologo /v:m
if ($LASTEXITCODE -ne 0) {
    Write-Host "Helper build failed (exit $LASTEXITCODE)."
    exit $LASTEXITCODE
}

$exe = Join-Path $repo "Bin\$Platform\$Configuration\TrafficMonitorSensors.exe"
if (-not (Test-Path -LiteralPath $exe)) {
    Write-Host "Build succeeded but $exe was not found."
    exit 1
}
Write-Host "Built: $exe"
