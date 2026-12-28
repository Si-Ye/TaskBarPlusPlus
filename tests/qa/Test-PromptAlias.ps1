#Requires -Version 7
param([Parameter(Mandatory)][string]$Runtime,[Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
$repo=(Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$base=[IO.Path]::GetFullPath($Output)
if (!(($base+[IO.Path]::DirectorySeparatorChar).StartsWith((Join-Path $repo 'artifacts\'),[StringComparison]::OrdinalIgnoreCase)) -or
    (Test-Path -LiteralPath $base)) { throw 'Choose a fresh QA directory in artifacts/.' }
$dir=Join-Path $base 'real'
$junction=Join-Path $base 'alias'
$exe=Join-Path $Runtime 'PromptLibrary.exe'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
New-Item -ItemType Junction -Path $junction -Target $dir | Out-Null
try {
    & python -B -X utf8 (Join-Path $PSScriptRoot 'native_alias.py') $exe $dir $junction
    if ($LASTEXITCODE) { throw 'Alias regression failed' }
} finally {
    # Delete the new alias only. Never recurse into it.
    $link=Get-Item -LiteralPath $junction -Force
    if ($link.LinkType -ne 'Junction' -or $link.FullName -ne $junction -or $link.Target -ne $dir) {
        throw 'Alias path changed. Left untouched.'
    }
    [IO.Directory]::Delete($link.FullName, $false)
}
