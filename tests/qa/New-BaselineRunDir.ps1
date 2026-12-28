#Requires -Version 7
<#
.SYNOPSIS
  为基线实跑准备隔离的便携运行目录。
.DESCRIPTION
  复制未修改的 Release (lite) exe 到新的运行目录，并写入
  global_cfg.ini (portable_mode=true) 与统一的 config.ini：
  CPU、内存、上传、下载 4 项，1000 ms 刷新，任务栏窗口可见、主窗口隐藏、关闭启动更新检查。
  所有基线版本（官方 930f175 / 基座 fd222be）使用完全相同的配置文本。
#>
param(
    [Parameter(Mandatory)][string]$SourceExe,
    [Parameter(Mandatory)][string]$RunDir,
    [string]$ConfigFile = (Join-Path $PSScriptRoot 'baseline-config.ini'),
    [switch]$Force
)
$ErrorActionPreference = 'Stop'
$SourceExe = (Resolve-Path -LiteralPath $SourceExe).Path
$RunDir = [IO.Path]::GetFullPath($RunDir)
if (Test-Path -LiteralPath $RunDir) {
    $items = @(Get-ChildItem -LiteralPath $RunDir -Force -ErrorAction Stop)
    if ($items.Count -gt 0) {
        if (-not $Force) { throw "运行目录非空: $RunDir (如需重建加 -Force)" }
        Remove-Item -LiteralPath $RunDir -Recurse -Force
    }
}
New-Item -ItemType Directory -Force -Path $RunDir | Out-Null
Copy-Item -LiteralPath $SourceExe -Destination (Join-Path $RunDir 'TrafficMonitor.exe')
if (-not (Test-Path -LiteralPath $ConfigFile)) { throw "缺少统一配置模板: $ConfigFile" }
Copy-Item -LiteralPath $ConfigFile -Destination (Join-Path $RunDir 'config.ini')
$utf8 = [Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText((Join-Path $RunDir 'global_cfg.ini'), "[config]`r`nportable_mode = true`r`n", $utf8)
$hash = (Get-FileHash -LiteralPath (Join-Path $RunDir 'TrafficMonitor.exe') -Algorithm SHA256).Hash
$meta = [ordered]@{
    createdAt = (Get-Date).ToString('o')
    sourceExe = $SourceExe
    runDir    = $RunDir
    exeSha256 = $hash
    configSha256 = (Get-FileHash -LiteralPath (Join-Path $RunDir 'config.ini') -Algorithm SHA256).Hash
}
$meta | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $RunDir 'run-meta.json') -Encoding utf8
Write-Output "$hash  $(Join-Path $RunDir 'TrafficMonitor.exe')"
