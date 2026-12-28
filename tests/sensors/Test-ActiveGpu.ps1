#Requires -Version 7
param([Parameter(Mandatory)][string]$BuildDir)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
$dir = (Resolve-Path -LiteralPath $BuildDir).Path
if (!(Test-Path -LiteralPath "$dir\pdh\stdafx.h")) { throw 'First run tests/sensors/run_tests.ps1 -BuildDir with this directory.' }
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (!$vs) {throw 'MSVC x64 tools not found'}
$build = Join-Path $dir 'build-active.cmd'
$cpp = Join-Path $root 'TrafficMonitor\PdhHardwareQuery'
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I "$dir\pdh" /I "$cpp" "$PSScriptRoot\active_gpu_test.cpp" "$cpp\ActiveDisplay.cpp" "$cpp\GpuUsage.cpp" "$cpp\PdhQuery.cpp" /Fe:"$dir\active_gpu.exe" /Fo:"$dir\pdh/" /link pdh.lib user32.lib || exit /b 2
"@ | Set-Content -LiteralPath $build -Encoding ascii
& $build
if ($LASTEXITCODE) {throw 'Failed to build protected GPU test'}
& (Join-Path $dir 'active_gpu.exe')
if ($LASTEXITCODE) {exit $LASTEXITCODE}
