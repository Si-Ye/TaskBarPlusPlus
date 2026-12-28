# Builds PromptLibrary.exe (Win32 GUI, C++17, /MT).
# Usage: pwsh -NoProfile -File PromptLibrary/build.ps1 [-Configuration Release|Debug] [-OutputDir <dir>]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [string]$OutputDir = ''
)

$ErrorActionPreference = 'Stop'
$here = (Resolve-Path -LiteralPath $PSScriptRoot).Path
$root = (Resolve-Path -LiteralPath (Join-Path $here '..')).Path
if (-not $OutputDir) { $OutputDir = Join-Path $root "Bin\x64\$Configuration" }
$OutputDir = [System.IO.Path]::GetFullPath($OutputDir)
$obj = Join-Path $here "build\obj-$Configuration"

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
    $vswhere2 = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    if (Test-Path -LiteralPath $vswhere2) { $vcvars = $vswhere2 }
}
if (-not $vcvars) { throw 'vcvars64.bat not found; install Visual Studio Build Tools with the C++ x64 toolset.' }

New-Item -ItemType Directory -Force -Path $obj, $OutputDir | Out-Null

$sources = @(
    'QuickCapture.cpp', 'SelfTest.cpp', 'Program.cpp', 'TextUtil.cpp', 'Json.cpp',
    'Template.cpp', 'PromptStore.cpp', 'Gui.cpp', 'GuiTheme.cpp', 'MarkdownPreview.cpp',
    'LibrarySession.cpp', 'PanelActions.cpp'
)
$optimize = if ($Configuration -eq 'Release') { '/O2' } else { '/Od /Zi' }
$runtime = if ($Configuration -eq 'Release') { '/MT' } else { '/MTd' }

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('@echo off')
$lines.Add("call `"$vcvars`" >nul")
$lines.Add('if errorlevel 1 exit /b 1')
$lines.Add("rc /nologo /fo `"$obj\PromptLibrary.res`" `"$here\PromptLibrary.rc`"")
$lines.Add('if errorlevel 1 exit /b 2')
$lines.Add("cl /nologo /std:c++17 $runtime $optimize /EHsc /W4 /DUNICODE /DUNICODE /source-charset:utf-8 /execution-charset:utf-8 /I `"$here`" /c /Fo`"$obj\\`" " + (($sources | ForEach-Object { "`"$here\$_`"" }) -join ' '))
$lines.Add('if errorlevel 1 exit /b 3')
$objs = ($sources | ForEach-Object { "`"$obj\$([System.IO.Path]::GetFileNameWithoutExtension($_)).obj`"" }) -join ' '
$lines.Add("link /nologo /SUBSYSTEM:WINDOWS /OUT:`"$OutputDir\PromptLibrary.exe`" $objs `"$obj\PromptLibrary.res`" UIAutomationCore.lib Ole32.lib OleAut32.lib User32.lib Gdi32.lib Shell32.lib Comdlg32.lib Comctl32.lib Advapi32.lib UxTheme.lib Dwmapi.lib winsqlite3.lib Gdiplus.lib Shcore.lib Imm32.lib")
$lines.Add('if errorlevel 1 exit /b 4')
$lines.Add('echo PROMPT_LIBRARY_BUILD_OK')
$cmdPath = Join-Path $obj 'build.cmd'
Set-Content -LiteralPath $cmdPath -Value $lines -Encoding ASCII

& cmd.exe /c "`"$cmdPath`""
if ($LASTEXITCODE -ne 0) { throw "PromptLibrary build failed (exit $LASTEXITCODE)" }
$exe = Join-Path $OutputDir 'PromptLibrary.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "Build finished but $exe is missing" }
Write-Host "Built: $exe"
