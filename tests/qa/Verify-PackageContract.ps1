#Requires -Version 7
# Never mutate working files. Exercise the real packager against synthetic copies.
param([Parameter(Mandatory)][string]$Output)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$copy = [IO.Path]::GetFullPath($Output)
$artifacts = [IO.Path]::GetFullPath((Join-Path $root 'artifacts')) + [IO.Path]::DirectorySeparatorChar
if (!$copy.StartsWith($artifacts,[StringComparison]::OrdinalIgnoreCase) -or (Test-Path -LiteralPath $copy)) {
    throw 'Choose an unused output path in artifacts/.'
}
. (Join-Path $root 'scripts\release-manifest.ps1')
$all = @(Get-TbppBuildInputs -Root $root | ForEach-Object { $_.Substring(66) })
$all += @('README_TaskBarPlusPlus.md','LICENSE','LICENSE_CN','THIRD_PARTY_NOTICES.md','artifacts\release-build.json')
$names = 'TrafficMonitor.exe','TrafficMonitorSensors.exe','PromptLibrary.exe'
foreach ($name in $names) { $all += "Bin\x64\Release (lite)\$name" }
foreach ($name in $all) {
    $dest = Join-Path $copy $name
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest)) | Out-Null
    [IO.File]::Copy((Join-Path $root $name), $dest, $false)
}
$baseline = (Get-Content -LiteralPath (Join-Path $copy 'artifacts\release-build.json') -Raw).Trim()
if ((Get-TbppBuildSeal -Root $copy) -ne $baseline) { throw 'Test copy is not the same build' }
function Invoke-PackageRefusal {
    param([string]$Expected,[string]$Scenario,[string]$Version = '1.87.2')
    $script = Join-Path $copy 'scripts\package-release.ps1'
    $messages = & pwsh -NoProfile -File $script -Version $Version 2>&1
    if (!$LASTEXITCODE -or (($messages -join ' ') -notmatch $Expected)) {
        throw "Missing intended rejection for $Scenario"
    }
    if (Test-Path -LiteralPath (Join-Path $copy 'dist')) { throw 'Invalid package was published' }
    "PASS rejected $Scenario"
}
Invoke-PackageRefusal 'Package label does not match' 'wrong version label' '1.88.0'
$test = Join-Path $copy 'PromptLibrary\Gui.cpp'
[IO.File]::AppendAllText($test, '// mismatched input')
Invoke-PackageRefusal 'Source or binaries changed' 'source drift after successful build'
[IO.File]::Copy((Join-Path $root 'PromptLibrary\Gui.cpp'), $test, $true)
if ((Get-TbppBuildSeal -Root $copy) -ne $baseline) { throw 'Source recheck after negative test failed' }
[IO.File]::AppendAllText((Join-Path $copy 'Bin\x64\Release (lite)\PromptLibrary.exe'),'QA')
Invoke-PackageRefusal 'Source or binaries changed' 'mismatched prompt executable'
if ((Get-TbppBuildSeal -Root $root) -ne $baseline) { throw 'Original build changed during testing' }
'PASS original three binaries and build sources remain unchanged'
