#Requires -Version 7
# Resolve the VS 2022 catalog installed with Build Tools. Cache development
# files locally; neither the compiler SDK nor the VSIX files go into a release.
param([string]$PackageCache)
$ErrorActionPreference='Stop'
$repo = Split-Path -Parent $PSScriptRoot
$locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$instance = & $locator -latest -version '[17.0,18.0)' -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property instanceId
if (!$instance) { throw 'VS 2022 C++ Build Tools not found.' }
$catalogFile = Join-Path $env:ProgramData "Microsoft\VisualStudio\Packages\_Instances\$instance\catalog.json"
$catalog = Get-Content -LiteralPath $catalogFile -Raw | ConvertFrom-Json -Depth 100
$root = Join-Path $repo 'artifacts\toolchain'
$target = Join-Path $root 'x64'
if (!$PackageCache) { $PackageCache = Join-Path $root 'packages' }
New-Item -ItemType Directory -Force -Path $PackageCache,$target | Out-Null
$variants = @($catalog.packages | Where-Object { $_.id -match '^Microsoft\.VC\.14\.\d+\.17\.\d+\.MFC\.Headers\.base$' })
if (!$variants.Count) { throw 'The VS instance lacks an MFC package catalog. Use the Visual Studio Installer.' }
$latest = $variants | Sort-Object { [version]$_.version } -Descending | Select-Object -First 1
$stem = $latest.id -replace '\.MFC\.Headers\.base$',''
foreach ($component in 'ATL.Headers','ATL.X64','MFC.Headers','MFC.X64') {
    $package = $catalog.packages | Where-Object id -EQ "$stem.$component.base" | Select-Object -First 1
    $payload = $package.payloads | Select-Object -First 1
    if (!$payload -or ([uri]$payload.url).Scheme -ne 'https' -or
        ([uri]$payload.url).Host -ne 'download.visualstudio.microsoft.com' -or
        $payload.sha256 -notmatch '^[0-9a-f]{64}$' -or $payload.fileName -notmatch '^[\w.-]+\.vsix$') {
        throw "Invalid Visual Studio manifest for $component"
    }
    $archive = Join-Path $PackageCache $payload.fileName
    if (!(Test-Path -LiteralPath $archive)) {
        Invoke-WebRequest -Uri $payload.url -SslProtocol Tls12 -OutFile $archive -TimeoutSec 60
    }
    if ((Get-FileHash -LiteralPath $archive).Hash -ne $payload.sha256) { throw "Mismatched package $archive" }
    [IO.Compression.ZipFile]::ExtractToDirectory($archive,$target,$true)
    Write-Host "$component verified ($($package.version))"
}
Get-ChildItem -Path (Join-Path $target 'Contents\VC\Tools\MSVC\*\atlmfc') -Directory | Select-Object -ExpandProperty FullName
