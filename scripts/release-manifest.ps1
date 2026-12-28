# The seal binds a successful full build to its exact source and three binaries.
function Get-TbppBuildInputs {
    param([string]$Root)
    $sources = @('TrafficMonitor','PromptLibrary','PluginDemo','include','scripts')
    $inputs = @('TrafficMonitor_Lite.sln','installer/default_config.ini')
    foreach ($folder in $sources) {
        Get-ChildItem -LiteralPath (Join-Path $Root $folder) -Recurse -File -Force |
            Where-Object { -not $_.LinkType -and [IO.Path]::GetRelativePath($Root,$_.FullName) -notmatch '[\\/](x64|x86|ARM64EC|Debug|Release|build|obj|\.vs)[\\/]' -and
                $_.Extension -in '.cpp','.c','.h','.hpp','.inl','.rc','.rc2','.vcxproj','.manifest','.ps1','.bat','.ico','.bmp','.png','.jpg','.cur','.xml','.ini','.def' } |
            ForEach-Object { $inputs += [IO.Path]::GetRelativePath($Root,$_.FullName).Replace('\','/') }
    }
    foreach ($file in $inputs | Sort-Object -Unique) {
        $hash = (Get-FileHash -LiteralPath (Join-Path $Root $file) -Algorithm SHA256).Hash
        "$hash  $file"
    }
}

function Get-TbppBuildSeal {
    param([string]$Root)
    $lines = @(Get-TbppBuildInputs -Root $Root)
    $fingerprint = [Convert]::ToHexString([System.Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes(($lines -join "`n"))))
    $files = [ordered]@{}
    foreach ($name in 'TrafficMonitor.exe','TrafficMonitorSensors.exe','PromptLibrary.exe') {
        $path = Join-Path $Root "Bin\x64\Release (lite)\$name"
        $files[$name] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    }
    [ordered]@{source=$fingerprint; binaries=$files} | ConvertTo-Json -Depth 4 -Compress
}
