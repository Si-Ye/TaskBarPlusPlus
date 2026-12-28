<#
.SYNOPSIS
    Creates the portable TaskBarPlusPlus release folder and zip with SHA256 hashes.

.DESCRIPTION
    Copies the runtime executables from Bin\x64\Release (lite) together with the
    license, third-party notices and Chinese quick-start README into
    dist\TaskBarPlusPlus-<Version>-x64\, writes a portable global_cfg.ini and
    SHA256SUMS.txt, then zips the folder.

.PARAMETER Version
    Package version label; defaults to 1.87.2.

.PARAMETER OutDir
    Output directory (default: dist).

.PARAMETER Force
    Archive any existing same-name folder/zip before publishing the new build.
#>
param(
    [ValidatePattern('^[0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.-]+)?$')]
    [string]$Version = '1.87.2',
    [string]$OutDir = 'dist',
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$runtimeDir = Join-Path $root 'Bin\x64\Release (lite)'
$outRoot = if ([IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $root $OutDir }
$pkgName = "TaskBarPlusPlus-$Version-x64"
$pkgDir = Join-Path $outRoot $pkgName
$zipPath = Join-Path $outRoot "$pkgName.zip"

$files = @('TrafficMonitor.exe', 'TrafficMonitorSensors.exe', 'PromptLibrary.exe')
foreach ($f in $files) {
    $p = Join-Path $runtimeDir $f
    if (-not (Test-Path -LiteralPath $p)) { throw "Missing runtime file $p; run scripts\build-release.ps1 first." }
}
$docs = @('README_TaskBarPlusPlus.md', 'LICENSE', 'LICENSE_CN', 'THIRD_PARTY_NOTICES.md')
foreach ($d in $docs) {
    if (-not (Test-Path -LiteralPath (Join-Path $root $d))) { throw "Missing document $d" }
}

. (Join-Path $PSScriptRoot 'release-manifest.ps1')
$sealPath = Join-Path $root 'artifacts\release-build.json'
if (!(Test-Path -LiteralPath $sealPath)) { throw 'Missing full-build stamp. Run scripts/build-release.ps1 first.' }
$stamp = (Get-Content -LiteralPath $sealPath -Raw -Encoding utf8).Trim()
if ($stamp -ne (Get-TbppBuildSeal -Root $root)) { throw 'Source or binaries changed since full build. Rebuild first.' }
$seal = $stamp | ConvertFrom-Json
$hostVersion = (Get-Item -LiteralPath (Join-Path $runtimeDir 'TrafficMonitor.exe')).VersionInfo.ProductVersion
if ($hostVersion -ne (($Version -split '-')[0] + '.0')) { throw 'Package label does not match executable version.' }
New-Item -ItemType Directory -Force -Path $outRoot | Out-Null
$outRoot = (Resolve-Path -LiteralPath $outRoot).Path
$existing = @($pkgDir,$zipPath,"$zipPath.sha256") | Where-Object { Test-Path -LiteralPath $_ }
if ($existing -and !$Force) { throw 'Output exists. Choose a new -OutDir or use -Force to preserve the old files in an archive.' }
$stage = Join-Path $outRoot ('.staging-' + [Guid]::NewGuid().ToString('N'))
$folder = Join-Path $stage $pkgName
$zip = Join-Path $stage "$pkgName.zip"
New-Item -ItemType Directory -Path $folder | Out-Null
foreach ($name in $files) {
    $dest = Join-Path $folder $name
    Copy-Item -LiteralPath (Join-Path $runtimeDir $name) -Destination $dest
    if ((Get-FileHash -LiteralPath $dest).Hash -ne $seal.binaries.$name) { throw "Changed during packaging: $name" }
}
foreach ($d in $docs) { Copy-Item -LiteralPath (Join-Path $root $d) -Destination (Join-Path $folder $d) }
Copy-Item -LiteralPath (Join-Path $root 'installer\default_config.ini') -Destination (Join-Path $folder 'default_config.ini')
$utf8 = [Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText((Join-Path $folder 'global_cfg.ini'), "[config]`r`nportable_mode = true`r`n", $utf8)
$versionText = @(
    "TaskBarPlusPlus $Version (Windows 11 x64)"
    "Base  fd222be1b63d4279bcffb0115132cc8d11dfa9bc"
    "Source SHA256  $($seal.source)"
) -join "`r`n"
[IO.File]::WriteAllText((Join-Path $folder 'VERSION.txt'), $versionText+"`r`n", $utf8)
$entries = @(Get-ChildItem -LiteralPath $folder -File | Sort-Object Name)
$lines = foreach ($entry in $entries) {
    $hash = (Get-FileHash -LiteralPath $entry.FullName).Hash.ToLowerInvariant()
    "$hash  $($entry.Name)"
}
[IO.File]::WriteAllText((Join-Path $folder 'SHA256SUMS.txt'),($lines -join "`r`n")+"`r`n",$utf8)
[IO.Compression.ZipFile]::CreateFromDirectory($folder,$zip,[IO.Compression.CompressionLevel]::Optimal,$true)
$zipHash = (Get-FileHash -LiteralPath $zip).Hash.ToLowerInvariant()
[IO.File]::WriteAllText("$zip.sha256","$zipHash  $pkgName.zip`r`n",$utf8)
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    if ($archive.Entries.Count -ne $entries.Count + 1) { throw 'Unexpected ZIP entry count' }
    foreach ($entry in $archive.Entries) {
        $expected = (Get-FileHash -LiteralPath (Join-Path $folder $entry.Name)).Hash
        $stream = $entry.Open()
        try {
            if ((Get-FileHash -InputStream $stream -Algorithm SHA256).Hash -ne $expected) { throw "Bad ZIP entry $($entry.Name)" }
        } finally { $stream.Dispose() }
    }
} finally { $archive.Dispose() }
if ($existing) {
    $backup = Join-Path $outRoot ('.previous-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $backup | Out-Null
    foreach ($prior in $existing) {
        $item = Get-Item -LiteralPath $prior -Force
        if ($item.LinkType -or [IO.Path]::GetDirectoryName($item.FullName) -ne $outRoot) { throw 'Unexpected existing output' }
        Move-Item -LiteralPath $item.FullName -Destination $backup
    }
    Write-Host "Prior package preserved in $backup"
}
foreach ($file in $folder,$zip,"$zip.sha256") {
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($file)) -ne $stage) { throw 'Invalid stage location' }
    Move-Item -LiteralPath $file -Destination $outRoot
}
if (@(Get-ChildItem -LiteralPath $stage -Force -ErrorAction Stop).Count -eq 0) {
    Remove-Item -LiteralPath $stage
}
Write-Host "Package folder $pkgDir"
Write-Host "Verified ZIP   $zipPath"
Write-Host "ZIP SHA256     $zipHash"
