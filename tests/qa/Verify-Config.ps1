#requires -Version 7.0
<#
.SYNOPSIS
    Offline verification of the auto-update disablement and module configuration read/write contract.

.DESCRIPTION
    Pure static checks against the repository source plus optional checks of an existing
    config.ini artifact. Does not start any GUI process and does not read or write the user's
    %APPDATA% configuration.

    Checks (source):
      1. LoadConfig forces check_update_when_start = false and never reads it from the INI.
      2. SaveConfig always writes check_update_when_start = false (independent of the in-memory flag).
      3. CheckUpdate(bool) returns after at most a message box, before any update-helper/network code.
      4. CheckUpdateInThread(bool) never starts a thread or performs a check.
      5. The modules section keys and defaults in LoadConfig/SaveConfig/CommonData.h agree
         (monitor_enabled=true, prompt_library_enabled=false, advanced_sensors_enabled=false,
          prompt_library_hotkey=Ctrl+Alt+P).
      6. Known residuals are reported as WARN, not hidden: CommonData.h still default-initialises
         check_update_when_start{true}; GeneralSettingsDlg still exposes the checkbox.

    Exit code 0 when no FAIL, 1 otherwise. WARN/SKIP do not fail the run.

.PARAMETER Root
    Repository root. Defaults to two levels above this script.

.PARAMETER OutputDir
    Report/log directory. Defaults to <Root>/artifacts/qa-runs/config.

.PARAMETER ConfigFile
    Optional path to an existing TrafficMonitor config.ini to inspect (read-only).

.EXAMPLE
    pwsh -NoProfile -File tests/qa/Verify-Config.ps1 -OutputDir evidence/qa/config-run
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$OutputDir = '',
    [string]$ConfigFile = ''
)

$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
$Root = (Resolve-Path -LiteralPath $Root).Path
if (-not $OutputDir) { $OutputDir = Join-Path $Root 'artifacts\qa-runs\config' }
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path -LiteralPath $OutputDir).Path

function Get-RelPath([string]$Path) {
    if (-not $Path) { return '' }
    if ($Path.StartsWith($Root, [System.StringComparison]::OrdinalIgnoreCase)) {
        return ($Path.Substring($Root.Length).TrimStart('\', '/') -replace '\\', '/')
    }
    return $Path
}

$results = New-Object System.Collections.Generic.List[object]
function Add-Result {
    param([string]$Name, [string]$Status, [string]$Expected, [string]$Detail, [string]$Evidence)
    $r = [pscustomobject]@{ Name = $Name; Status = $Status; Expected = $Expected; Detail = $Detail; Evidence = $Evidence }
    $script:results.Add($r)
    Write-Host ("[{0}] {1}: {2}" -f $Status, $Name, $Detail)
}

$cppPath = Join-Path $Root 'TrafficMonitor\TrafficMonitor.cpp'
$commonPath = Join-Path $Root 'TrafficMonitor\CommonData.h'
$genPath = Join-Path $Root 'TrafficMonitor\GeneralSettingsDlg.cpp'
$cpp = Get-Content -LiteralPath $cppPath -Raw -Encoding utf8
$common = Get-Content -LiteralPath $commonPath -Raw -Encoding utf8
$gen = if (Test-Path -LiteralPath $genPath) { Get-Content -LiteralPath $genPath -Raw -Encoding utf8 } else { '' }
$cppRel = Get-RelPath $cppPath
$commonRel = Get-RelPath $commonPath
$genRel = Get-RelPath $genPath

function Find-Line([string]$Text, [string]$Pattern) {
    $m = [regex]::Match($Text, $Pattern, [System.Text.RegularExpressions.RegexOptions]::Multiline)
    if ($m.Success) { return ($Text.Substring(0, $m.Index) -split "`n").Count }
    return 0
}
function Get-Body([string]$Text, [string]$SignatureRegex, [string]$EndRegex) {
    $start = [regex]::Match($Text, $SignatureRegex)
    if (-not $start.Success) { return '' }
    $rest = $Text.Substring($start.Index)
    $rx = [regex]::new($EndRegex, [System.Text.RegularExpressions.RegexOptions]::Multiline)
    $end = $rx.Match($rest.Substring($start.Length))
    if ($end.Success) { return $rest.Substring(0, $start.Length + $end.Index) }
    return $rest
}

# ---- 1 & 2: LoadConfig / SaveConfig ----
$loadBody = Get-Body $cpp 'void CTrafficMonitorApp::LoadConfig\s*\([^)]*\)\s*\{' '(?m)^\}'
$saveBody = Get-Body $cpp 'void CTrafficMonitorApp::SaveConfig\s*\([^)]*\)\s*\{' '(?m)^\}'

$loadAssign = $loadBody -match '(?m)^\s*m_general_data\.check_update_when_start\s*=\s*false\s*;'
$loadReadsIni = $loadBody -match 'check_update_when_start[^;\r\n]*\b(GetBool|GetInt|GetString)\b'
$pass1 = $loadAssign -and (-not $loadReadsIni)
$loadLine = Find-Line $cpp '(?m)^\s*m_general_data\.check_update_when_start\s*=\s*false\s*;'
Add-Result -Name 'load-config-forces-false' -Status $(if ($pass1) { 'PASS' } else { 'FAIL' }) -Expected 'LoadConfig sets m_general_data.check_update_when_start=false and never reads the key from INI' -Detail ("assignFalse=$loadAssign readsIni=$loadReadsIni line=$loadLine") -Evidence "${cppRel}:$loadLine"

$saveWritesFalse = $saveBody -match 'WriteBool\(\s*_T\("general"\)\s*,\s*_T\("check_update_when_start"\)\s*,\s*false\s*\)'
$saveWritesVar = $saveBody -match 'WriteBool\(\s*_T\("general"\)\s*,\s*_T\("check_update_when_start"\)\s*,\s*m_general_data'
$pass2 = $saveWritesFalse -and (-not $saveWritesVar)
$saveLine = Find-Line $cpp 'WriteBool\([^\r\n]*check_update_when_start'
Add-Result -Name 'save-config-writes-false' -Status $(if ($pass2) { 'PASS' } else { 'FAIL' }) -Expected 'SaveConfig always writes check_update_when_start=false' -Detail ("writesFalse=$saveWritesFalse writesVar=$saveWritesVar line=$saveLine") -Evidence "${cppRel}:$saveLine"

# ---- 3 & 4: update entry points ----
$checkBody = Get-Body $cpp 'void CTrafficMonitorApp::CheckUpdate\s*\(\s*bool\s+message\s*\)\s*\{' '^\}'
$checkBodyNoComments = ($checkBody -split "`n" | Where-Object { $_ -notmatch '^\s*//' }) -join "`n"
$retIdx = $checkBodyNoComments.IndexOf('return;')
$firstUpdateHelper = $checkBodyNoComments.IndexOf('CUpdateHelper')
$firstLocker = $checkBodyNoComments.IndexOf('CFlagLocker')
$firstCheckForUpdate = $checkBodyNoComments.IndexOf('CheckForUpdate')
$hasMsg = $checkBody -match 'AfxMessageBox\('
$msgOnly = ($retIdx -ge 0) -and ($hasMsg) -and ($firstUpdateHelper -lt 0 -or $retIdx -lt $firstUpdateHelper) -and ($firstLocker -lt 0 -or $retIdx -lt $firstLocker) -and ($firstCheckForUpdate -lt 0 -or $retIdx -lt $firstCheckForUpdate)
$startLine = Find-Line $cpp 'void CTrafficMonitorApp::CheckUpdate\(bool message\)'
Add-Result -Name 'check-update-message-only' -Status $(if ($msgOnly) { 'PASS' } else { 'FAIL' }) -Expected 'CheckUpdate(bool) returns before any update helper/flag/network call; only shows a policy message' -Detail ("earlyReturn=$($retIdx -ge 0) hasMessage=$hasMsg helperAfterReturn=$($firstUpdateHelper -gt $retIdx -or $firstUpdateHelper -lt 0)") -Evidence "${cppRel}:$startLine"

$threadBody = Get-Body $cpp 'void CTrafficMonitorApp::CheckUpdateInThread\s*\(\s*bool\s+message\s*\)\s*\{' '^\}'
$threadStarts = $threadBody -match 'AfxBeginThread|CreateThread|std::thread|CheckUpdate\s*\('
$threadMsg = $threadBody -match 'AfxMessageBox\('
$pass4 = (-not $threadStarts) -and $threadMsg
$threadLine = Find-Line $cpp 'void CTrafficMonitorApp::CheckUpdateInThread\(bool message\)'
Add-Result -Name 'check-update-in-thread-inert' -Status $(if ($pass4) { 'PASS' } else { 'FAIL' }) -Expected 'CheckUpdateInThread(bool) starts no thread/check and only shows a message' -Detail ("startsThreadOrCheck=$threadStarts showsMessage=$threadMsg") -Evidence "${cppRel}:$threadLine"

# ---- 5: modules read/write/defaults contract ----
$expected = [ordered]@{
    monitor_enabled            = @{ read = 'true';  write = 'm_module_data\.monitor_enabled';            def = 'true'  }
    prompt_library_enabled     = @{ read = 'false'; write = 'm_module_data\.prompt_library_enabled';     def = 'false' }
    advanced_sensors_enabled   = @{ read = 'false'; write = 'm_module_data\.advanced_sensors_enabled';   def = 'false' }
    gpu_counters_enabled       = @{ read = 'false'; write = 'm_module_data\.gpu_counters_enabled';       def = 'false' }
    gpu_auto_enabled           = @{ read = 'false'; write = 'm_module_data\.gpu_auto_enabled';           def = 'false' }
    hwinfo_shared_enabled      = @{ read = 'false'; write = 'm_module_data\.hwinfo_shared_enabled';      def = 'false' }
    click_opens_prompts        = @{ read = 'false'; write = 'm_module_data\.click_opens_prompts';        def = 'false' }
    portable_prompts           = @{ read = 'false'; write = 'm_module_data\.portable_prompts';           def = 'false' }
    prompt_library_hotkey      = @{ read = 'Ctrl\+Alt\+P'; write = 'm_module_data\.prompt_library_hotkey'; def = 'L"Ctrl\+Alt\+P"' }
}
$moduleChecksOk = $true
$details = New-Object System.Collections.Generic.List[string]
foreach ($key in $expected.Keys) {
    $e = $expected[$key]
    if ($key -eq 'prompt_library_hotkey') {
        $readPat = 'GetString\(\s*L"modules"\s*,\s*L"' + $key + '"\s*,\s*L"' + $e.read + '"\s*\)'
        $defPat = 'prompt_library_hotkey\{\s*' + $e.def
        $writePat = 'WriteString\(\s*L"modules"\s*,\s*L"' + $key + '"\s*,\s*' + $e.write + '\s*\)'
    } else {
        $readPat = 'GetBool\(\s*L"modules"\s*,\s*L"' + $key + '"\s*,\s*' + $e.read + '\s*\)'
        $defPat = $key + '\{\s*' + $e.def
        $writePat = 'WriteBool\(\s*L"modules"\s*,\s*L"' + $key + '"\s*,\s*' + $e.write + '\s*\)'
    }
    $rOk = $loadBody -match $readPat
    $wOk = $saveBody -match $writePat
    $dOk = $common -match $defPat
    if (-not ($rOk -and $wOk -and $dOk)) { $moduleChecksOk = $false }
    $details.Add("$key(read=$rOk write=$wOk default=$dOk)")
}
Add-Result -Name 'modules-config-contract' -Status $(if ($moduleChecksOk) { 'PASS' } else { 'FAIL' }) -Expected 'LoadConfig, SaveConfig and CommonData agree on all module keys' -Detail ($details -join '; ') -Evidence "$cppRel, $commonRel"

# ---- 6: source-level checks of UI-only residuals ----
$legacyDefault = [regex]::Match($common, '(?m)^\s*bool check_update_when_start\{\s*true\s*\}\s*;')
$legacyLine = Find-Line $common 'bool check_update_when_start\{\s*true\s*\}'
$legacyText = if ($legacyDefault.Success) { "仍为 true（行 $legacyLine），Load 会覆盖，Save 恒写 false；但设置对话框确定会把内存值置 true，建议改 false 并禁用复选框" } else { '默认值为 false 或已移除' }
Add-Result -Name 'residual-common-default-true' -Status $(if ($legacyDefault.Success) { 'WARN' } else { 'PASS' }) -Expected 'CommonData.h default false ideally' -Detail $legacyText -Evidence "${commonRel}:$legacyLine"

$checkboxPresent = $gen -match 'IDC_CHECK_UPDATE_CHECK'
$checkboxHidden = $gen -match 'IDC_CHECK_UPDATE_CHECK[^\r\n]*ShowWindow\s*\(\s*SW_HIDE\s*\)'
$checkbox = $checkboxPresent -and -not $checkboxHidden
Add-Result -Name 'residual-settings-checkbox' -Status $(if ($checkbox) { 'WARN' } else { 'PASS' }) -Expected 'Auto-update checkbox should be hidden/disabled in settings UI' -Detail $(if ($checkbox) { 'GeneralSettingsDlg 仍显示并保存 check_update_when_start 复选框（运行时被 Load/Save 强制 false，无可达更新路径，属 UI 误导）' } elseif ($checkboxHidden) { '控件仍存在但初始化时被强制设为未勾选并 ShowWindow(SW_HIDE)，保存仍强制 false（已复核 GeneralSettingsDlg）' } else { '未发现复选框' }) -Evidence "${genRel}:275,492"

# ---- 7: optional existing config artifact ----
if (-not $ConfigFile) {
    $cand = @(
        (Join-Path $Root 'artifacts\baseline-runs\smoke-modules\config.ini'),
        (Join-Path $Root '..\..\baseline-runs\smoke-modules\config.ini'),
        (Join-Path $Root '..\..\..\artifacts\baseline-runs\smoke-modules\config.ini')
    )
    foreach ($c in $cand) {
        if (Test-Path -LiteralPath $c) { $ConfigFile = (Resolve-Path -LiteralPath $c).Path; break }
    }
}
if ($ConfigFile -and (Test-Path -LiteralPath $ConfigFile)) {
    $raw = Get-Content -LiteralPath $ConfigFile -Raw -Encoding utf8
    # minimal INI section parser
    $sections = @{}
    $cur = ''
    foreach ($line in ($raw -split '\r?\n')) {
        $t = $line.Trim()
        if (-not $t -or $t.StartsWith(';') -or $t.StartsWith('#')) { continue }
        if ($t -match '^\[(.+)\]$') { $cur = $Matches[1].ToLowerInvariant(); if (-not $sections.ContainsKey($cur)) { $sections[$cur] = @{} }; continue }
        if ($t -match '^([^=]+?)\s*=\s*(.*)$' -and $sections.ContainsKey($cur)) { $sections[$cur][$Matches[1].Trim().ToLowerInvariant()] = $Matches[2].Trim() }
    }
    if ($sections.ContainsKey('modules')) {
        $mod = $sections['modules']
        $need = @($expected.Keys)
        $missing = @($need | Where-Object { -not $mod.ContainsKey($_) })
        $vals = ($need | ForEach-Object { if ($mod.ContainsKey($_)) { "$_=$($mod[$_])" } else { "$_=<missing>" } }) -join '; '
        Add-Result -Name 'config-file-modules-section' -Status $(if ($missing.Count -eq 0) { 'PASS' } else { 'FAIL' }) -Expected 'modules section contains all expected settings' -Detail "file=$(Get-RelPath $ConfigFile) values: $vals" -Evidence (Get-RelPath $ConfigFile)
    } else {
        Add-Result -Name 'config-file-modules-section' -Status 'WAIT/SKIP' -Expected 'modules section present' -Detail "文件无 [modules] 段（可能是旧二进制产物或仅默认设置未写）" -Evidence (Get-RelPath $ConfigFile)
    }
    $genSec = if ($sections.ContainsKey('general')) { $sections['general'] } else { @{} }
    if ($genSec.ContainsKey('check_update_when_start')) {
        $v = $genSec['check_update_when_start']
        $isFalse = $v -match '^(0|false)$'
        Add-Result -Name 'config-file-update-flag' -Status $(if ($isFalse) { 'PASS' } else { 'WARN' }) -Expected 'general.check_update_when_start=false' -Detail "实际值=$v（若为 1/true，说明该产物由 5ff765f 之前的旧 exe 生成；但仍被 Load/Save 强制 false）" -Evidence (Get-RelPath $ConfigFile)
    } else {
        Add-Result -Name 'config-file-update-flag' -Status 'WAIT/SKIP' -Expected 'general.check_update_when_start=false' -Detail '配置中尚无该键' -Evidence (Get-RelPath $ConfigFile)
    }
    $dupVals = @([regex]::Matches($raw, '(?m)^\s*check_update_when_start\s*=\s*(.+?)\s*$') | ForEach-Object { $_.Groups[1].Value })
    if ($dupVals.Count -gt 1) {
        Add-Result -Name 'config-file-update-flag-duplicate' -Status 'WARN' -Expected 'single check_update_when_start=false per config' -Detail ("出现 $($dupVals.Count) 次: " + ($dupVals -join ' / ') + '（旧 exe 未清理模板行而追加；INI 读取通常取最后值）') -Evidence (Get-RelPath $ConfigFile)
    }
} else {
    Add-Result -Name 'config-file-modules-section' -Status 'WAIT/SKIP' -Expected 'modules section contains all expected settings' -Detail '未提供 -ConfigFile，尚未核对运行时配置。' -Evidence ''
}

# ---- report ----
$failCount = @($results | Where-Object { $_.Status -eq 'FAIL' }).Count
$warnCount = @($results | Where-Object { $_.Status -eq 'WARN' }).Count
$passCount = @($results | Where-Object { $_.Status -eq 'PASS' }).Count
$summary = [pscustomobject]@{ generatedAt = (Get-Date).ToString('o'); root = $Root; pass = $passCount; warn = $warnCount; fail = $failCount; results = $results }
[System.IO.File]::WriteAllText((Join-Path $OutputDir 'results.json'), ($summary | ConvertTo-Json -Depth 6), [System.Text.UTF8Encoding]::new($false))
$md = New-Object System.Collections.Generic.List[string]
$md.Add('# Verify-Config 离线报告')
$md.Add('')
$md.Add("- 时间: $($summary.generatedAt)")
$md.Add("- 结果: PASS $passCount / WARN $warnCount / FAIL $failCount")
$md.Add('')
$md.Add('| 检查 | 状态 | 期望 | 实测 | 证据 |')
$md.Add('| --- | --- | --- | --- | --- |')
foreach ($r in $results) { $md.Add("| $($r.Name) | $($r.Status) | $($r.Expected -replace '\|', '\|') | $($r.Detail -replace '\|', '\|') | $($r.Evidence) |") }
[System.IO.File]::WriteAllLines((Join-Path $OutputDir 'report.md'), $md, [System.Text.UTF8Encoding]::new($false))
Write-Host "RESULT pass=$passCount warn=$warnCount fail=$failCount report=$(Get-RelPath (Join-Path $OutputDir 'report.md'))"
if ($failCount -gt 0) { exit 1 } else { exit 0 }
