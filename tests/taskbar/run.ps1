# TaskbarCore 纯逻辑测试：编译并运行
param(
    [string]$WorktreeRoot = ''
)
$ErrorActionPreference = 'Stop'
if (-not $WorktreeRoot) {
    $WorktreeRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
}
$outDir = Join-Path $env:TEMP 'taskbar-core-test\build'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) {
    Write-Host "vcvars64.bat not found: $vcvars"
    exit 2
}
$coreCpp = Join-Path $WorktreeRoot 'TrafficMonitor\TaskbarCore.cpp'
$testCpp = Join-Path $PSScriptRoot 'test_core.cpp'
$exe = Join-Path $outDir 'test_core.exe'
$cl = "`"$vcvars`" >nul && cl /nologo /std:c++17 /utf-8 /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /Fo`"$outDir\\`" /Fe`"$exe`" `"$coreCpp`" `"$testCpp`""
$out = cmd /c $cl 2>&1
$out | ForEach-Object { Write-Host $_ }
if ($LASTEXITCODE -ne 0) {
    Write-Host "COMPILE FAILED exit=$LASTEXITCODE"
    exit $LASTEXITCODE
}
& $exe
$code = $LASTEXITCODE
Write-Host "TEST EXIT=$code"
exit $code
