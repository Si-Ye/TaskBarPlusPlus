#Requires -Version 7
param(
    [string]$OutputDir = '',
    [string]$AtlmfcRoot = ''
)
$ErrorActionPreference='Stop'
$repo=(Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if(-not $OutputDir){$OutputDir=Join-Path $repo 'artifacts\plugin-validation'}
$OutputDir=[IO.Path]::GetFullPath($OutputDir)
$artifactRoot=[IO.Path]::GetFullPath((Join-Path $repo 'artifacts'))+[IO.Path]::DirectorySeparatorChar
if(-not $OutputDir.StartsWith($artifactRoot,[StringComparison]::OrdinalIgnoreCase)){throw 'Plugin test output must be an isolated directory under this worktree artifacts/.'}
$temp=Join-Path $OutputDir 'temp'
$dllDir=Join-Path $OutputDir 'plugins'
$obj=Join-Path $OutputDir 'obj'
$config=Join-Path $OutputDir 'config'
New-Item -ItemType Directory -Force -Path $temp,$dllDir,$obj,$config | Out-Null
$oldTemp=$env:TEMP;$oldTmp=$env:TMP
try{
    $env:TEMP=$temp;$env:TMP=$temp
    $vswhere='C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    $install=(& $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property installationPath).Trim()
    if(-not $AtlmfcRoot){
        foreach($tool in Get-ChildItem -LiteralPath (Join-Path $install 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending){
            $candidate=Join-Path $tool.FullName 'atlmfc'
            if(Test-Path -LiteralPath (Join-Path $candidate 'include\afxwin.h')){$AtlmfcRoot=$candidate;break}
        }
    }
    if(-not $AtlmfcRoot -or -not (Test-Path -LiteralPath (Join-Path $AtlmfcRoot 'include\afxwin.h'))){throw 'MFC/ATL not found; pass -AtlmfcRoot to an installed atlmfc directory.'}
    $vcvars=Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
    $msbuild=Join-Path $install 'MSBuild\Current\Bin\amd64\MSBuild.exe'
    $bat=Join-Path $OutputDir 'build-tests.cmd'
    $lines=@('@echo off','setlocal',('call "'+$vcvars+'" >nul'),('cd /d "'+$repo+'"'),
        ('set "INCLUDE='+$AtlmfcRoot+'\include;%INCLUDE%"'),('set "LIB='+$AtlmfcRoot+'\lib\x64;%LIB%"'))
    $modes=@{good=0;'crash-init'=1;'hang-init'=2;'crash-data'=3;'hang-data'=4;invalid=5;oversize=6;legacy=7;'crash-draw'=8;'no-options'=9;'crash-options'=10;'hang-options'=11}
    foreach($name in $modes.Keys){
        $lines+=('cl /nologo /std:c++20 /EHsc /MD /utf-8 /W4 /LD /I include /DFAULT_MODE={0} tests\plugins\synthetic_plugin.cpp /Fo:"{1}\{2}.obj" /Fe:"{3}\{2}.dll" /link user32.lib gdi32.lib || exit /b 1' -f $modes[$name],$obj,$name,$dllDir)
    }
    $driver=Join-Path $OutputDir 'plugin_test_driver.exe'
    $lines+=('cl /nologo /std:c++20 /EHsc /MD /utf-8 /W4 /DUNICODE /D_UNICODE /D_AFXDLL /DTBPP_PLUGIN_TEST_MFC=1 /I include /I TrafficMonitor tests\plugins\test_driver.cpp TrafficMonitor\PluginIsolation.cpp TrafficMonitor\PluginIsolationWorker.cpp /Fo:"{0}/" /Fe:"{1}" /link user32.lib gdi32.lib shell32.lib msimg32.lib gdiplus.lib ole32.lib || exit /b 2' -f $obj,$driver)
    [IO.File]::WriteAllText($bat,($lines -join "`r`n")+"`r`n",[Text.Encoding]::ASCII)
    & cmd /c "`"$bat`"" *>&1 | Tee-Object -FilePath (Join-Path $OutputDir 'build-tests.log') | Out-Null
    if($LASTEXITCODE -ne 0){Select-String -LiteralPath (Join-Path $OutputDir 'build-tests.log') -Pattern ': error |fatal error |error LNK' | Select-Object -Last 12 | ForEach-Object {$_.Line}|Out-Host;throw 'Plugin test build failed'}
    $demoObj=Join-Path $obj 'demo'
    New-Item -ItemType Directory -Force -Path $demoObj | Out-Null
    & $msbuild (Join-Path $repo 'PluginDemo\PluginDemo.vcxproj') /nologo /m:1 /v:m '/p:Configuration=Release' '/p:Platform=x64' '/p:PreferredToolArchitecture=x64' "/p:OutDir=$dllDir\" "/p:IntDir=$demoObj\" "/p:VC_ATLMFC_IncludePath=$AtlmfcRoot\include" "/p:VC_LibraryPath_ATL_x64=$AtlmfcRoot\lib\x64" "/p:MFC_KeyFile=$AtlmfcRoot\lib\x64\mfcs140u.lib" "/p:ATL_KeyFile=$AtlmfcRoot\lib\x64\atls.lib" '/p:DebugInformationFormat=OldStyle' '/p:GenerateDebugInformation=false' '/p:MultiProcessorCompilation=false' *>&1 |
        Tee-Object -FilePath (Join-Path $OutputDir 'build-demo.log') | Out-Null
    if($LASTEXITCODE -ne 0){throw 'PluginDemo build failed'}
    & $driver $dllDir $config (Join-Path $dllDir 'PluginDemo.dll') *>&1 |
        Tee-Object -FilePath (Join-Path $OutputDir 'test-run.log') | Out-Host
    exit $LASTEXITCODE
}finally{$env:TEMP=$oldTemp;$env:TMP=$oldTmp}
