#Requires -Version 7
param([Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
$vswhere='C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (!$vs) {throw 'MSVC x64 not found'}
$dest=(New-Item -ItemType Directory -Path $Output -ErrorAction Stop).FullName
$build=Join-Path $dest 'build.cmd'
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 2
cl /nologo /std:c++20 /MT /O2 /EHsc /W4 /DUNICODE /D_UNICODE /utf-8 "$PSScriptRoot\display_route_test.cpp" /Fe:"$dest\display-route.exe" /Fo:"$dest\display-route.obj" || exit /b 3
"$dest\display-route.exe"
exit /b %ERRORLEVEL%
"@ | Set-Content -LiteralPath $build -Encoding ascii
& $build
exit $LASTEXITCODE
