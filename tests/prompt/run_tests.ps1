# Compiles the store and invisible native Edit tests. No clipboard or visible UI.
# Usage: pwsh -NoProfile -File tests/prompt/run_tests.ps1
$ErrorActionPreference = 'Stop'
$here = (Resolve-Path -LiteralPath $PSScriptRoot).Path
$root = (Resolve-Path -LiteralPath (Join-Path $here '..\..')).Path
$pl = Join-Path $root 'PromptLibrary'
$obj = Join-Path $here 'build'
New-Item -ItemType Directory -Force -Path $obj | Out-Null

$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = ''
if (Test-Path -LiteralPath $vswhere) {
    $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if ($inst) {
        $cand = Join-Path $inst 'VC\Auxiliary\Build\vcvars64.bat'
        if (Test-Path -LiteralPath $cand) { $vcvars = $cand }
    }
}
if (-not $vcvars) {
    $fallback = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    if (Test-Path -LiteralPath $fallback) { $vcvars = $fallback }
}
if (-not $vcvars) { throw 'vcvars64.bat not found.' }

$cmd = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /MT /O2 /EHsc /W4 /DUNICODE /DUNICODE /source-charset:utf-8 /execution-charset:utf-8 /I "$pl" /c /Fo"$obj\\" "$pl\TextUtil.cpp" "$pl\Json.cpp" "$pl\Template.cpp" "$pl\PromptStore.cpp" "$here\PromptStoreTests.cpp"
if errorlevel 1 exit /b 3
link /nologo /OUT:"$obj\PromptStoreTests.exe" "$obj\TextUtil.obj" "$obj\Json.obj" "$obj\Template.obj" "$obj\PromptStore.obj" "$obj\PromptStoreTests.obj" winsqlite3.lib Shell32.lib Ole32.lib
if errorlevel 1 exit /b 4
"$obj\PromptStoreTests.exe"
if errorlevel 1 exit /b 5
cl /nologo /std:c++17 /MT /O2 /EHsc /W4 /DUNICODE /D_UNICODE /utf-8 /I "$pl" "$here\NativeEditTests.cpp" /Fo"$obj\NativeEditTests.obj" /Fe"$obj\NativeEditTests.exe" user32.lib
if errorlevel 1 exit /b 6
"$obj\NativeEditTests.exe"
exit /b %ERRORLEVEL%
"@
$cmdPath = Join-Path $obj 'run.cmd'
Set-Content -LiteralPath $cmdPath -Value $cmd -Encoding ASCII
& cmd.exe /c "`"$cmdPath`""
exit $LASTEXITCODE
