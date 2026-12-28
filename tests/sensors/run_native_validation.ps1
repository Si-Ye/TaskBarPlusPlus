#Requires -Version 7
param([string]$OutputDir = '')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $OutputDir) { $OutputDir = Join-Path $repo 'artifacts\hardware-validation' }
$OutputDir = [IO.Path]::GetFullPath($OutputDir)
$temp = Join-Path $OutputDir 'temp'
New-Item -ItemType Directory -Force -Path $temp | Out-Null
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
try {
    $env:TEMP = $temp
    $env:TMP = $temp
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    $install = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property installationPath
    $msbuild = Join-Path $install.Trim() 'MSBuild\Current\Bin\amd64\MSBuild.exe'
    & $msbuild (Join-Path $repo 'TrafficMonitor\Sensors\TrafficMonitorSensors.vcxproj') '/p:Configuration=Release' '/p:Platform=x64' '/m:1' '/nologo' '/v:m' '/p:DebugInformationFormat=OldStyle' '/p:GenerateDebugInformation=false' '/p:MultiProcessorCompilation=false' *>&1 |
        Tee-Object -FilePath (Join-Path $OutputDir 'helper-build.log') | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $helper = Join-Path $repo 'Bin\x64\Release\TrafficMonitorSensors.exe'
    & (Join-Path $PSScriptRoot 'run_tests.ps1') -BuildDir (Join-Path $OutputDir 'tests') -HelperExe $helper *>&1 |
        Tee-Object -FilePath (Join-Path $OutputDir 'test-run.log') | Out-Host
    exit $LASTEXITCODE
} finally {
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
}
