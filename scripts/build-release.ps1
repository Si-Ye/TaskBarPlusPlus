<#
.SYNOPSIS
    Builds the TaskBarPlusPlus x64 Release (Lite) binaries from source.

.DESCRIPTION
    Reproducible build entry:
      1. Host  : TrafficMonitor_Lite.sln, Configuration "Release (lite)", Platform x64
      2. Helper: TrafficMonitor\Sensors\build_helper.ps1  -> TrafficMonitorSensors.exe
      3. Prompt: PromptLibrary\build.ps1                  -> PromptLibrary.exe
    The helper and prompt-library executables are copied next to TrafficMonitor.exe
    in Bin\x64\Release (lite) so a clean runtime folder can be made from that directory.

    Requirements: Visual Studio 2022 Build Tools (MSVC x64 + MSBuild) and MFC/ATL.
    If MFC/ATL is not installed, pass -AtlmfcRoot pointing to an atlmfc directory
    (the local checkout may keep one under artifacts\toolchain\x64\Contents\VC\Tools\MSVC\<ver>\atlmfc).

.PARAMETER RunTests
    Runs storage, panel selftest, sensor, taskbar geometry and plugin process tests.

.EXAMPLE
    pwsh -NoProfile -File scripts\build-release.ps1 -RunTests
#>
param(
    [string]$AtlmfcRoot = '',
    [switch]$RunTests,
    [switch]$SkipHost,
    [switch]$SkipHelper,
    [switch]$SkipPromptLibrary
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
Set-Location $root

function Find-MSBuild {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $found = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
        if ($found -and (Test-Path -LiteralPath $found.Trim())) { return $found.Trim() }
    }
    $fallback = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\amd64\MSBuild.exe'
    if (Test-Path -LiteralPath $fallback) { return $fallback }
    throw 'MSBuild.exe not found. Install Visual Studio Build Tools with the C++ x64 toolset.'
}

function Find-Atlmfc {
    param([string]$Explicit)
    if ($Explicit) {
        if (Test-Path -LiteralPath (Join-Path $Explicit 'include\afxwin.h')) { return (Resolve-Path -LiteralPath $Explicit).Path }
        throw "AtlmfcRoot does not look like an atlmfc directory: $Explicit"
    }
    $candidates = @()
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $installs = & $vswhere -products * -property installationPath 2>$null
        foreach ($inst in $installs) {
            $msvcRoot = Join-Path $inst 'VC\Tools\MSVC'
            if (Test-Path -LiteralPath $msvcRoot) {
                $candidates += (Get-ChildItem -LiteralPath $msvcRoot -Directory | Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'atlmfc' })
            }
        }
    }
    $candidates += 'C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\*\atlmfc'
    $local = Join-Path $root 'artifacts\toolchain\x64\Contents\VC\Tools\MSVC\*\atlmfc'
    foreach ($pattern in @($local)) {
        foreach ($d in (Get-ChildItem -Path $pattern -Directory -ErrorAction SilentlyContinue)) { $candidates += $d.FullName }
    }
    foreach ($c in $candidates) {
        if ($c -and (Test-Path -LiteralPath (Join-Path $c 'include\afxwin.h')) -and (Test-Path -LiteralPath (Join-Path $c 'lib\x64\mfcs140u.lib'))) {
            return (Resolve-Path -LiteralPath $c).Path
        }
    }
    throw 'MFC/ATL not found. Install the MSVC v143 ATL/MFC component or pass -AtlmfcRoot <...\atlmfc>.'
}

$runtimeDir = Join-Path $root 'Bin\x64\Release (lite)'
. (Join-Path $PSScriptRoot 'release-manifest.ps1')
$seal = Join-Path $root 'artifacts\release-build.json'
$fullBuild = !$SkipHost -and !$SkipHelper -and !$SkipPromptLibrary
$initialInputs = if ($fullBuild) { @(Get-TbppBuildInputs -Root $root) }
$msbuild = Find-MSBuild
$buildLog = Join-Path $root 'artifacts\build-release-host.log'
New-Item -ItemType Directory -Force -Path (Join-Path $root 'artifacts') | Out-Null
New-Item -ItemType Directory -Force -Path $runtimeDir | Out-Null

if (-not $SkipHost) {
    $atl = Find-Atlmfc -Explicit $AtlmfcRoot
    $include = Join-Path $atl 'include'
    $lib = Join-Path $atl 'lib\x64'
    Write-Host "== Host: MSBuild TrafficMonitor_Lite.sln [Release (lite)|x64]"
    $env:_CL_ = '/MP2'
    # A full release may follow a different toolset path; never reuse its MFC PCH.
    $buildTarget = if ($fullBuild) { '/t:Rebuild' } else { '/t:Build' }
    & $msbuild (Join-Path $root 'TrafficMonitor_Lite.sln') $buildTarget '/p:Configuration=Release (lite)' /p:Platform=x64 /p:PreferredToolArchitecture=x64 "/p:VC_ATLMFC_IncludePath=$include" "/p:VC_LibraryPath_ATL_x64=$lib" "/p:MFC_KeyFile=$lib\mfcs140u.lib" "/p:ATL_KeyFile=$lib\atls.lib" /m:1 /nologo /v:m "/flp:logfile=$buildLog;verbosity=normal;encoding=UTF-8" | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Select-String -LiteralPath $buildLog -Pattern ': error |: fatal error ' | Select-Object -Last 12 | ForEach-Object { $_.Line } | Write-Host
        throw "Host build failed (exit $LASTEXITCODE). See $buildLog"
    }
    Write-Host 'Host build OK'
}

if (-not $SkipHelper) {
    Write-Host '== Helper: TrafficMonitorSensors.exe'
    & pwsh -NoProfile -File (Join-Path $root 'TrafficMonitor\Sensors\build_helper.ps1') -Configuration Release -Platform x64 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "Helper build failed (exit $LASTEXITCODE)" }
    $helper = Join-Path $root 'Bin\x64\Release\TrafficMonitorSensors.exe'
    if (-not (Test-Path -LiteralPath $helper)) { throw "Missing helper output $helper" }
    Copy-Item -LiteralPath $helper -Destination (Join-Path $runtimeDir 'TrafficMonitorSensors.exe') -Force
    Write-Host 'Helper build OK'
}

if (-not $SkipPromptLibrary) {
    Write-Host '== PromptLibrary: PromptLibrary.exe'
    & pwsh -NoProfile -File (Join-Path $root 'PromptLibrary\build.ps1') -Configuration Release | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "PromptLibrary build failed (exit $LASTEXITCODE)" }
    $prompt = Join-Path $root 'Bin\x64\Release\PromptLibrary.exe'
    if (-not (Test-Path -LiteralPath $prompt)) { throw "Missing prompt library output $prompt" }
    Copy-Item -LiteralPath $prompt -Destination (Join-Path $runtimeDir 'PromptLibrary.exe') -Force
    Write-Host 'PromptLibrary build OK'
}

Write-Host ''
Write-Host '== Runtime files'
foreach ($name in 'TrafficMonitor.exe', 'TrafficMonitorSensors.exe', 'PromptLibrary.exe') {
    $p = Join-Path $runtimeDir $name
    if (Test-Path -LiteralPath $p) {
        $h = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash
        Write-Host ("{0,-28} {1,10} bytes  SHA256={2}" -f $name, (Get-Item -LiteralPath $p).Length, $h)
    } else {
        Write-Host ("MISSING: {0}" -f $p)
    }
}

if ($RunTests) {
    Write-Host ''
    Write-Host '== Tests'
    & (Join-Path $runtimeDir 'PromptLibrary.exe') --selftest | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "PromptLibrary --selftest failed (exit $LASTEXITCODE)" }
    & pwsh -NoProfile -File (Join-Path $root 'tests\prompt\run_tests.ps1')
    if ($LASTEXITCODE -ne 0) { throw "Prompt store tests failed (exit $LASTEXITCODE)" }
    & pwsh -NoProfile -File (Join-Path $root 'tests\sensors\run_tests.ps1') -HelperExe (Join-Path $runtimeDir 'TrafficMonitorSensors.exe')
    if ($LASTEXITCODE -ne 0) { throw "Sensor tests failed (exit $LASTEXITCODE)" }
    & pwsh -NoProfile -File (Join-Path $root 'tests\taskbar\run.ps1')
    if ($LASTEXITCODE -ne 0) { throw "Taskbar tests failed (exit $LASTEXITCODE)" }
    if (!$SkipHost) {
        & pwsh -NoProfile -File (Join-Path $root 'tests\plugins\run_tests.ps1') -AtlmfcRoot $atl
        if ($LASTEXITCODE -ne 0) { throw "Plugin isolation tests failed (exit $LASTEXITCODE)" }
    }
    Write-Host 'All selected tests passed'
}

if ($fullBuild) {
    if (Compare-Object -ReferenceObject $initialInputs -DifferenceObject @(Get-TbppBuildInputs -Root $root)) {
        throw 'Build inputs changed while compiling. Rebuild the current source.'
    }
    $stamp = Get-TbppBuildSeal -Root $root
    Set-Content -LiteralPath $seal -Encoding utf8 -Value $stamp
    Write-Host "Verified full build recorded in $seal"
}
