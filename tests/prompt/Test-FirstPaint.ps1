#Requires -Version 7
param([Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
$root=(Resolve-Path -LiteralPath "$PSScriptRoot\..\..").Path
$obj="$root\PromptLibrary\build\obj-Release"
$pieces=@('QuickCapture','TextUtil','Json','Template','PromptStore','Gui','GuiTheme','MarkdownPreview','LibrarySession','PanelActions')
$objects=($pieces | ForEach-Object { '"'+(Resolve-Path -LiteralPath "$obj\$_.obj").Path+'"' }) -join ' '
$vswhere='C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (!$vs) {throw 'MSVC not found'}
$dest=(New-Item -ItemType Directory -Path $Output -ErrorAction Stop).FullName
$build=Join-Path $dest 'build.cmd'
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /std:c++17 /MT /O2 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE /I "$root\PromptLibrary" "$PSScriptRoot\FirstPaintTests.cpp" /Fe:"$dest\FirstPaint.exe" /Fo:"$dest\FirstPaint.obj" /link /manifest:no $objects "$obj\PromptLibrary.res" UIAutomationCore.lib Ole32.lib OleAut32.lib User32.lib Gdi32.lib Shell32.lib Comdlg32.lib Comctl32.lib Advapi32.lib UxTheme.lib Dwmapi.lib winsqlite3.lib Gdiplus.lib Shcore.lib Imm32.lib
exit /b %ERRORLEVEL%
"@ | Set-Content -LiteralPath $build -Encoding ascii
& $build
if ($LASTEXITCODE) {throw 'Cannot compile first-paint test'}
$errorsSeen=0
foreach ($theme in 'dark','light') {
    foreach ($view in 'browse','new') {
        $log="$dest\$theme-$view.txt"
        # SW_HIDE would also suppress ShowWindow on the private desktop.
        # CREATE_NO_WINDOW suppresses the console alone.
        $start=[Diagnostics.ProcessStartInfo]::new("$dest\FirstPaint.exe")
        $start.UseShellExecute=$false
        $start.CreateNoWindow=$true
        $start.WorkingDirectory=$dest
        $start.RedirectStandardOutput=$true
        $start.ArgumentList.Add($theme)
        $start.ArgumentList.Add($view)
        $child=[Diagnostics.Process]::Start($start)
        if (!$child.WaitForExit(12000)) {
            $child.Kill()
            $child.StandardOutput.ReadToEnd()
            throw 'First paint test timeout on the private desktop'
        }
        $child.StandardOutput.ReadToEnd() | Set-Content -LiteralPath $log
        "$theme $view exit=$($child.ExitCode) "+(Get-Content -LiteralPath $log -Raw)
        if ($child.ExitCode -ne 0) {$errorsSeen++}
    }
}
if ($errorsSeen) {throw "First paint test failed for $errorsSeen views"}
'PASS four synchronous first paints'
