#Requires -Version 7
# Build two unmodified Git snapshots in an isolated directory. Never run the reference EXEs here.
param([Parameter(Mandatory)][string]$Output,[string]$AtlmfcRoot)
$ErrorActionPreference='Stop'
$repo=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
$base=[IO.Path]::GetFullPath($Output)
$allowed=(Join-Path $repo 'artifacts')+[IO.Path]::DirectorySeparatorChar
if(!(($base+[IO.Path]::DirectorySeparatorChar).StartsWith($allowed,[StringComparison]::OrdinalIgnoreCase)) -or (Test-Path -LiteralPath $base)){throw 'Use a fresh comparison folder below artifacts.'}
$vswhere=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=(& $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property installationPath).Trim()
$msbuild=Join-Path $vs 'MSBuild\Current\Bin\amd64\MSBuild.exe'
if(!$AtlmfcRoot) {
    $sdk=@(Get-ChildItem -LiteralPath (Join-Path $repo 'artifacts\toolchain\x64\Contents\VC\Tools\MSVC') -Directory -ErrorAction SilentlyContinue)
    $sdk+=@(Get-ChildItem -LiteralPath (Join-Path $vs 'VC\Tools\MSVC') -Directory)
    foreach($item in $sdk|Sort-Object Name -Descending){
        $possible=Join-Path $item.FullName 'atlmfc'
        if((Test-Path -LiteralPath "$possible\include\afxwin.h") -and (Test-Path -LiteralPath "$possible\lib\x64\mfcs140u.lib")){$AtlmfcRoot=$possible;break}
    }
}
$include=(Resolve-Path -LiteralPath "$AtlmfcRoot\include").Path
$lib=(Resolve-Path -LiteralPath "$AtlmfcRoot\lib\x64").Path
$versions=[ordered]@{official='930f17533d6098989ebad62f210aa97d75ef174b';base='fd222be1b63d4279bcffb0115132cc8d11dfa9bc'}
$env:_CL_='/MP2'
$env:TEMP=(New-Item -ItemType Directory -Path "$base\temp" -Force).FullName
$env:TMP=$env:TEMP
foreach($name in $versions.Keys) {
    $revision=$versions[$name]
    if((git -C $repo rev-parse "$revision^{commit}") -ne $revision){throw "Missing $name original"}
    git -C $repo archive "--output=$base\$name.zip" --format=zip $revision -- TrafficMonitor PluginDemo include TrafficMonitor_Lite.sln LICENSE LICENSE_CN
    if($LASTEXITCODE) {throw 'Source archive failed'}
    $work=Join-Path $base $name
    [IO.Compression.ZipFile]::ExtractToDirectory("$base\$name.zip",$work)
    $log=Join-Path $base "$name-build.log"
    "Building $name $revision"
    & $msbuild (Join-Path $work 'TrafficMonitor_Lite.sln') /t:Rebuild '/p:Configuration=Release (lite)' /p:Platform=x64 /p:PreferredToolArchitecture=x64 "/p:VC_ATLMFC_IncludePath=$include" "/p:VC_LibraryPath_ATL_x64=$lib" "/p:MFC_KeyFile=$lib\mfcs140u.lib" "/p:ATL_KeyFile=$lib\atls.lib" /m:1 /nologo /v:m "/flp:logfile=$log;verbosity=normal;encoding=UTF-8" | Out-Null
    if ($LASTEXITCODE -ne 0){
        Select-String -LiteralPath $log -Pattern ': (fatal )?error ' | Select-Object -First 4 | ForEach-Object {$_.Line.Substring(0,[Math]::Min(165,$_.Line.Length))}
        throw "$name build failed"
    }
    $exe=Join-Path $work 'Bin\x64\Release (lite)\TrafficMonitor.exe'
    $item=Get-Item -LiteralPath $exe
    "$name sha256=$((Get-FileHash -LiteralPath $exe).Hash) version=$($item.VersionInfo.ProductVersion)"
}
'PASS both pristine x64 references built'
