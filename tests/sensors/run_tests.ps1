<#
.SYNOPSIS
    Builds and runs the sensor test suite (JSON, worker client, PDH lazy query).

.DESCRIPTION
    Produces console test binaries under artifacts/build/tests using the
    Visual Studio 2022 BuildTools toolchain, then runs:
      json_test.exe        -- SensorJson parser/serializer round trips
      client_test.exe      -- SensorWorkerClient against fake_sensor_worker.exe
      pdh_lazy_test.exe    -- CPdhQuery demand-driven lifecycle (real PdhQuery.cpp)
    When a built TrafficMonitorSensors.exe is present (or -HelperExe is passed),
    it also smoke-tests the helper: --list, --once and serve-mode query/shutdown.

.PARAMETER BuildDir
    Output directory for test binaries; defaults to artifacts/build/tests.

.PARAMETER HelperExe
    Optional path to a built TrafficMonitorSensors.exe. If omitted, common
    output locations next to the worktree are searched.

.PARAMETER SkipPdh
    Skip the PDH lazy-lifecycle test.

.PARAMETER SkipHelper
    Skip the real helper smoke tests.
#>
param(
    [string]$BuildDir = '',
    [string]$HelperExe = '',
    [switch]$SkipPdh,
    [switch]$SkipHelper
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'artifacts\build\tests' }
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$BuildDir = (Resolve-Path $BuildDir).Path

function Get-Vcvars {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($install) {
            $candidate = Join-Path $install.Trim() 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path -LiteralPath $candidate) { return $candidate }
        }
    }
    $fallback = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    if (Test-Path -LiteralPath $fallback) { return $fallback }
    throw 'vcvars64.bat not found; install Visual Studio Build Tools with the C++ toolset.'
}

$vcvars = Get-Vcvars
$results = [System.Collections.Generic.List[object]]::new()

function Invoke-External {
    param([string]$File, [string[]]$Arguments, [string]$Label, [string]$LogPath)
    $output = & $File @Arguments 2>&1
    $code = $LASTEXITCODE
    if ($LogPath) { $output | Set-Content -LiteralPath $LogPath -Encoding utf8 }
    $output | ForEach-Object { $_ }
    $results.Add([pscustomobject]@{ Test = $Label; ExitCode = $code })
    return $code
}

function Build-TestBinaries {
    $bat = Join-Path $BuildDir 'build_tests.bat'
    $obj = Join-Path $BuildDir 'obj'
    New-Item -ItemType Directory -Force -Path $obj | Out-Null
    $lines = @(
        '@echo off',
        'setlocal',
        ('call "' + $vcvars + '" >nul'),
        ('cd /d "' + $repo + '"'),
        ('if not exist "' + $BuildDir + '" mkdir "' + $BuildDir + '"'),
        ('if not exist "' + $obj + '" mkdir "' + $obj + '"'),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\fake_sensor_worker.cpp /Fe:"{0}\fake_sensor_worker.exe" /Fo:"{1}\fake_sensor_worker.obj" || exit /b 1' -f $BuildDir, $obj),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\client_test.cpp TrafficMonitor\Sensors\SensorWorkerClient.cpp /Fe:"{0}\client_test.exe" /Fo:"{1}/" /link /SUBSYSTEM:CONSOLE || exit /b 2' -f $BuildDir, $obj),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\json_test.cpp /Fe:"{0}\json_test.exe" /Fo:"{1}\json_test.obj" || exit /b 3' -f $BuildDir, $obj),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\gpu_aggregation_test.cpp /Fe:"{0}\gpu_aggregation_test.exe" /Fo:"{1}\gpu_aggregation_test.obj" || exit /b 5' -f $BuildDir, $obj),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\hwinfo_test.cpp /Fe:"{0}\hwinfo_test.exe" /Fo:"{1}\hwinfo_test.obj" || exit /b 6' -f $BuildDir, $obj),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\service_fake_collector.cpp TrafficMonitor\Sensors\TrafficMonitorSensors.cpp /Fe:"{0}\service_fake_helper.exe" /Fo:"{1}/" || exit /b 8' -f $BuildDir, $obj),
        ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /I TrafficMonitor\Sensors tests\sensors\service_test.cpp TrafficMonitor\Sensors\SensorWorkerClient.cpp /Fe:"{0}\service_test.exe" /Fo:"{1}/" || exit /b 9' -f $BuildDir, $obj)
    )
    if (-not $SkipPdh) {
        $pdhDir = Join-Path $BuildDir 'pdh'
        New-Item -ItemType Directory -Force -Path $pdhDir | Out-Null
        Copy-Item -LiteralPath (Join-Path $repo 'TrafficMonitor\PdhHardwareQuery\PdhQuery.cpp') -Destination (Join-Path $pdhDir 'PdhQuery.cpp') -Force
        $stub = @'
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tchar.h>
#include <string>
#include <vector>
class CString {
public:
    CString() = default;
    CString(LPCTSTR text) : value_(text ? text : L"") {}
    const wchar_t* GetString() const { return value_.c_str(); }
private:
    std::wstring value_;
};
'@
        Set-Content -LiteralPath (Join-Path $pdhDir 'stdafx.h') -Value $stub -Encoding ascii
        $lines += ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I "{0}" /I "TrafficMonitor\PdhHardwareQuery" /I "tests\sensors" "tests\sensors\pdh_lazy_test.cpp" "{0}\PdhQuery.cpp" /Fe:"{1}\pdh_lazy_test.exe" /Fo:"{0}/" /link pdh.lib || exit /b 4' -f $pdhDir, $BuildDir)
        $lines += ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I "tests\sensors\fakes" /I "{0}" /I "TrafficMonitor\PdhHardwareQuery" /I "tests\sensors" "tests\sensors\pdh_state_test.cpp" "{0}\PdhQuery.cpp" "TrafficMonitor\PdhHardwareQuery\DiskUsage.cpp" "TrafficMonitor\PdhHardwareQuery\GpuUsage.cpp" /Fe:"{1}\pdh_state_test.exe" /Fo:"{0}/" || exit /b 7' -f $pdhDir, $BuildDir)
        $lines += ('cl /nologo /std:c++20 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I "tests\sensors\fakes" /I "TrafficMonitor\PdhHardwareQuery" /I "TrafficMonitor\Sensors" /I "tests\sensors" "tests\sensors\gpu_worker_test.cpp" "{0}\PdhQuery.cpp" "TrafficMonitor\PdhHardwareQuery\GpuUsage.cpp" "TrafficMonitor\Sensors\SensorCollector.cpp" /Fe:"{1}\gpu_worker_test.exe" /Fo:"{0}/" /link powrprof.lib advapi32.lib || exit /b 10' -f $pdhDir, $BuildDir)
    }
    $lines += 'echo BUILD_OK'
    Set-Content -LiteralPath $bat -Value ($lines -join "`r`n") -Encoding ascii
    Write-Host "== building test binaries =="
    cmd /c "`"$bat`""
    if ($LASTEXITCODE -ne 0) {
        $results.Add([pscustomobject]@{ Test = 'build-test-binaries'; ExitCode = $LASTEXITCODE })
        return $false
    }
    return $true
}

function Find-Helper {
    if ($HelperExe) {
        if (-not (Test-Path -LiteralPath $HelperExe)) { throw "HelperExe not found: $HelperExe" }
        return (Resolve-Path -LiteralPath $HelperExe).Path
    }
    $candidates = @(
        (Join-Path $repo 'Bin\x64\Release\TrafficMonitorSensors.exe'),
        (Join-Path $repo 'Bin\x64\Release (lite)\TrafficMonitorSensors.exe'),
        (Join-Path $repo 'x64\Release\TrafficMonitorSensors.exe'),
        (Join-Path $repo 'artifacts\build\TrafficMonitorSensors.exe')
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) { return (Resolve-Path -LiteralPath $candidate).Path }
    }
    return $null
}

function Test-Helper {
    param([string]$Exe)
    Write-Host "== helper smoke: $Exe =="
    $list = & $Exe --list 2>&1
    $listCode = $LASTEXITCODE
    $list | ForEach-Object { $_ }
    $results.Add([pscustomobject]@{ Test = 'helper --list'; ExitCode = $listCode })
    if ($listCode -ne 0) { return }

    $once = & $Exe --once --queries 'cpu.load_percent,memory.used_percent' 2>&1
    $onceCode = $LASTEXITCODE
    $once | ForEach-Object { $_ }
    $results.Add([pscustomobject]@{ Test = 'helper --once'; ExitCode = $onceCode })

    $inputFile = Join-Path $BuildDir 'helper_requests.jsonl'
    $outputFile = Join-Path $BuildDir 'helper_responses.jsonl'
    $errorFile = Join-Path $BuildDir 'helper_stderr.txt'
    $requestText = @'
{"id":1,"queries":["cpu.load_percent"]}
{"id":2,"queries":["memory.used_percent"]}
{"id":3,"cmd":"shutdown"}
'@
    [IO.File]::WriteAllText($inputFile, ($requestText -replace "`r`n", "`n") + "`n", [Text.UTF8Encoding]::new($false))
    if (Test-Path -LiteralPath $outputFile) { Remove-Item -LiteralPath $outputFile -Force }
    if (Test-Path -LiteralPath $errorFile) { Remove-Item -LiteralPath $errorFile -Force }
    $proc = Start-Process -FilePath $Exe -ArgumentList @('--idle-timeout-ms', '15000', '--request-timeout-ms', '5000') -WorkingDirectory $BuildDir -RedirectStandardInput $inputFile -RedirectStandardOutput $outputFile -RedirectStandardError $errorFile -PassThru -NoNewWindow
    $finished = $proc.WaitForExit(20000)
    if (-not $finished) {
        try { $proc.Kill($true) } catch {}
        Add-Content -LiteralPath $outputFile -Value 'HARNESS_TIMEOUT'
    }
    $code = if ($finished) { $proc.ExitCode } else { 124 }
    $responses = if (Test-Path -LiteralPath $outputFile) { Get-Content -LiteralPath $outputFile -Encoding utf8 } else { @() }
    $responses | ForEach-Object { $_ }
    $responseCount = @($responses | Where-Object { $_ -match '^\s*\{' }).Count
    $allOk = ($finished -and $code -eq 0 -and $responseCount -ge 2)
    if (-not $allOk) {
        Write-Host "helper serve smoke failed: finished=$finished exit=$code responses=$responseCount"
        if (Test-Path -LiteralPath $errorFile) { Get-Content -LiteralPath $errorFile -ErrorAction SilentlyContinue }
    }
    $results.Add([pscustomobject]@{ Test = 'helper serve query+shutdown'; ExitCode = $(if ($allOk) { 0 } else { 1 }) })
}

Push-Location $repo
try {
    if (-not (Build-TestBinaries)) { throw 'test binary build failed' }

    Invoke-External -File (Join-Path $BuildDir 'json_test.exe') -Arguments @() -Label 'json_test' -LogPath (Join-Path $BuildDir 'json_test.out.txt') | Out-Null
    Invoke-External -File (Join-Path $BuildDir 'gpu_aggregation_test.exe') -Arguments @() -Label 'gpu_aggregation_test' -LogPath (Join-Path $BuildDir 'gpu_aggregation_test.out.txt') | Out-Null
    Invoke-External -File (Join-Path $BuildDir 'hwinfo_test.exe') -Arguments @() -Label 'hwinfo_test' -LogPath (Join-Path $BuildDir 'hwinfo_test.out.txt') | Out-Null
    Invoke-External -File (Join-Path $BuildDir 'client_test.exe') -Arguments @((Join-Path $BuildDir 'fake_sensor_worker.exe')) -Label 'client_test' -LogPath (Join-Path $BuildDir 'client_test.out.txt') | Out-Null
    Invoke-External -File (Join-Path $BuildDir 'service_test.exe') -Arguments @((Join-Path $BuildDir 'service_fake_helper.exe')) -Label 'service_test' -LogPath (Join-Path $BuildDir 'service_test.out.txt') | Out-Null
    if (-not $SkipPdh) {
        Invoke-External -File (Join-Path $BuildDir 'pdh_lazy_test.exe') -Arguments @() -Label 'pdh_lazy_test' -LogPath (Join-Path $BuildDir 'pdh_lazy_test.out.txt') | Out-Null
        Invoke-External -File (Join-Path $BuildDir 'pdh_state_test.exe') -Arguments @() -Label 'pdh_state_test' -LogPath (Join-Path $BuildDir 'pdh_state_test.out.txt') | Out-Null
        Invoke-External -File (Join-Path $BuildDir 'gpu_worker_test.exe') -Arguments @() -Label 'gpu_worker_test' -LogPath (Join-Path $BuildDir 'gpu_worker_test.out.txt') | Out-Null
    }

    if (-not $SkipHelper) {
        $helper = Find-Helper
        if ($helper) { Test-Helper -Exe $helper }
        else { Write-Host 'helper smoke skipped: TrafficMonitorSensors.exe not built yet' }
    }
} finally {
    Pop-Location
}

Write-Host ''
Write-Host '== summary =='
$results | Format-Table -AutoSize | Out-String | Write-Host
$failed = @($results | Where-Object { $_.ExitCode -ne 0 })
if ($failed.Count -gt 0) {
    Write-Host ("FAILED: " + (($failed | ForEach-Object { $_.Test }) -join ', '))
    exit 1
}
Write-Host 'ALL TESTS PASSED'
exit 0
