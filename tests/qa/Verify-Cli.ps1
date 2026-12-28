#requires -Version 7.0
<#
.SYNOPSIS
    Non-GUI QA verification for the CLI surfaces, the prompt store tests, and the sensor tests.

.DESCRIPTION
    Runs only console / non-GUI entry points. Never opens a window, never touches the user's
    real prompt database (every call passes an explicit --db under the temp area), and never
    launches TrafficMonitor.exe or any GUI mode of PromptLibrary.exe.

    Covers:
      * PromptLibrary --selftest, --help and valid import/export/backup/restore round trip
      * failure paths: missing exe, missing import file, malformed JSON, trailing JSON content,
        missing database, corrupt restore backup, unknown argument
      * tests/prompt/run_tests.ps1 (PromptStoreTests.exe)
      * tests/sensors/run_tests.ps1 (json_test, client_test, pdh_lazy_test, optional helper smoke)

.PARAMETER Root
    Repository root. Defaults to two levels above this script.

.PARAMETER PromptExe
    Use this PromptLibrary.exe instead of building one. A missing file fails the run up front.

.PARAMETER BuildDir
    Where compiled QA binaries go. Defaults to <Root>/artifacts/build/qa/cli.

.PARAMETER OutputDir
    Where logs and the report go. Defaults to <Root>/artifacts/qa-runs/cli.

.PARAMETER SkipPromptTests
    Skip tests/prompt/run_tests.ps1.

.PARAMETER SkipSensorTests
    Skip tests/sensors/run_tests.ps1.

.PARAMETER SkipSensorHelperSmoke
    Pass -SkipHelper to tests/sensors/run_tests.ps1.

.PARAMETER TimeoutSec
    Per-process timeout in seconds (default 180).

.PARAMETER SensorRetry
    Extra attempts for tests/sensors/run_tests.ps1 when it fails (default 0 = report the failure).
    The upstream pdh_lazy_test is known to fail intermittently (PDH first-sample timing after
    a query is reopened). When a retry passes, the row is marked Flaky (shown as PASS-FLAKY)
    in report.md/results.json so the instability stays visible and is never reported as clean.

.EXAMPLE
    pwsh -NoProfile -File tests/qa/Verify-Cli.ps1 -OutputDir evidence/qa/cli-run -SensorRetry 2
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$PromptExe = '',
    [string]$HelperExe = '',
    [string]$BuildDir = '',
    [string]$OutputDir = '',
    [switch]$SkipPromptTests,
    [switch]$SkipSensorTests,
    [switch]$SkipSensorHelperSmoke,
    [int]$SensorRetry = 0,
    [int]$TimeoutSec = 180
)

$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
$Root = (Resolve-Path -LiteralPath $Root).Path
if (-not $BuildDir) { $BuildDir = Join-Path $Root 'artifacts\build\qa\cli' }
if (-not $OutputDir) { $OutputDir = Join-Path $Root 'artifacts\qa-runs\cli' }
New-Item -ItemType Directory -Force -Path $BuildDir, $OutputDir | Out-Null
$BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path
$OutputDir = (Resolve-Path -LiteralPath $OutputDir).Path
$stdoutDir = Join-Path $OutputDir 'stdout'
New-Item -ItemType Directory -Force -Path $stdoutDir | Out-Null

$script:seq = 0
$results = New-Object System.Collections.Generic.List[object]

function Get-RelPath([string]$Path) {
    if (-not $Path) { return '' }
    if ($Path.StartsWith($Root, [System.StringComparison]::OrdinalIgnoreCase)) {
        return ($Path.Substring($Root.Length).TrimStart('\', '/') -replace '\\', '/')
    }
    return $Path
}

function Join-ArgLine([string[]]$Arguments) {
    ($Arguments | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }) -join ' '
}

function Invoke-Cli {
    param([string]$Exe, [string[]]$Arguments, [int]$Timeout = $TimeoutSec)
    $script:seq++
    $tag = '{0:d3}' -f $script:seq
    $outFile = Join-Path $stdoutDir "$tag-out.txt"
    $errFile = Join-Path $stdoutDir "$tag-err.txt"
    $argLine = Join-ArgLine $Arguments
    $display = "$Exe $argLine"
    $info = [pscustomobject]@{ ExitCode = $null; Out = ''; Err = ''; LaunchError = ''; TimedOut = $false; OutFile = $outFile; ErrFile = $errFile; Display = $display }
    try {
        $p = Start-Process -FilePath $Exe -ArgumentList $argLine -WorkingDirectory $Root -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput $outFile -RedirectStandardError $errFile -ErrorAction Stop
    } catch {
        $info.LaunchError = $_.Exception.Message
        return $info
    }
    $exited = $p.WaitForExit($Timeout * 1000)
    if (-not $exited) {
        $info.TimedOut = $true
        try { $p.Kill($true) } catch { }
        try { [void]$p.WaitForExit(5000) } catch { }
    }
    try { if ($p.HasExited) { $info.ExitCode = $p.ExitCode } } catch { }
    if (Test-Path -LiteralPath $outFile) { $info.Out = Get-Content -LiteralPath $outFile -Raw -Encoding utf8 -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath $errFile) { $info.Err = Get-Content -LiteralPath $errFile -Raw -Encoding utf8 -ErrorAction SilentlyContinue }
    return $info
}

function Add-Result {
    param(
        [string]$Area,
        [string]$Name,
        [string]$Command,
        [string]$Expected,
        [bool]$Passed,
        [string]$Detail,
        [string]$Evidence,
        [switch]$Flaky
    )
    $r = [pscustomobject]@{ Area = $Area; Name = $Name; Command = $Command; Expected = $Expected; Passed = $Passed; Flaky = [bool]$Flaky; Detail = $Detail; Evidence = $Evidence }
    $script:results.Add($r)
    $mark = if ($Passed -and $Flaky) { 'PASS-FLAKY' } elseif ($Passed) { 'PASS' } else { 'FAIL' }
    Write-Host ("[{0}] {1}/{2}: {3}" -f $mark, $Area, $Name, ($Detail -replace '\r?\n', ' '))
}

function Test-Expected {
    param($Info, [int[]]$ExitCodes, [string[]]$Contains = @(), [string[]]$NotContains = @())
    $text = "$($Info.Out)`n$($Info.Err)"
    $ok = ($Info.ExitCode -ne $null) -and ($ExitCodes -contains [int]$Info.ExitCode) -and (-not $Info.TimedOut) -and (-not $Info.LaunchError)
    foreach ($c in $Contains) { if ($text -notlike "*$c*") { $ok = $false } }
    foreach ($n in $NotContains) { if ($text -like "*$n*") { $ok = $false } }
    return $ok
}

function Get-ResultDetail($Info) {
    if ($Info.LaunchError) { return "launch error: $($Info.LaunchError)" }
    $head = (($Info.Out + "`n" + $Info.Err) -split '\r?\n' | Where-Object { $_.Trim() } | Select-Object -Last 1)
    return "exit=$($Info.ExitCode) timedOut=$($Info.TimedOut) last='$head'"
}

# ---------- 1. PromptLibrary binary ----------
$builtExe = Join-Path $BuildDir 'PromptLibrary.exe'
if ($PromptExe) {
    if (-not (Test-Path -LiteralPath $PromptExe)) {
        Add-Result -Area 'setup' -Name 'prompt-exe' -Command "Test-Path $PromptExe" -Expected 'exists' -Passed $false -Detail "PromptExe 不存在: $PromptExe" -Evidence ''
        Write-Host 'PromptExe 不存在，终止其余 CLI 检查。'; exit 1
    }
    $PromptExe = (Resolve-Path -LiteralPath $PromptExe).Path
} elseif (Test-Path -LiteralPath $builtExe) {
    $PromptExe = $builtExe
} else {
    Write-Host 'Building PromptLibrary.exe (non-GUI)...'
    try {
        & pwsh -NoProfile -File (Join-Path $Root 'PromptLibrary\build.ps1') -Configuration Release -OutputDir $BuildDir 2>&1 |
            Tee-Object -FilePath (Join-Path $stdoutDir 'prompt-build.log') | Out-Null
        $buildExit = $LASTEXITCODE
    } catch { $buildExit = -1 }
    $builtExe = Join-Path $BuildDir 'PromptLibrary.exe'
    $okBuild = ($buildExit -eq 0) -and (Test-Path -LiteralPath $builtExe)
    Add-Result -Area 'build' -Name 'PromptLibrary' -Command 'PromptLibrary/build.ps1 -Configuration Release -OutputDir <BuildDir>' -Expected 'exit 0 + PromptLibrary.exe' -Passed $okBuild -Detail "exit=$buildExit exe=$(Test-Path -LiteralPath $builtExe)" -Evidence (Get-RelPath (Join-Path $stdoutDir 'prompt-build.log'))
    if (-not $okBuild) {
        [System.IO.File]::WriteAllText((Join-Path $OutputDir 'results.json'), ($results | ConvertTo-Json -Depth 5), [System.Text.UTF8Encoding]::new($false))
        exit 1
    }
    $PromptExe = $builtExe
}

$exeRel = Get-RelPath $PromptExe
$exeHash = (Get-FileHash -LiteralPath $PromptExe -Algorithm SHA256).Hash
Write-Host "PromptExe: $PromptExe (SHA256 $exeHash)"

$tmp = Join-Path $OutputDir 'temp'
if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$db = Join-Path $tmp 'qa-prompts.sqlite3'
$importJson = Join-Path $tmp 'import.json'
$reimportJson = Join-Path $tmp 'reimport.json'
$exportJson = Join-Path $tmp 'export.json'
$backupFile = Join-Path $tmp 'backup.sqlite3'
$badJson = Join-Path $tmp 'bad.json'
$trailingJson = Join-Path $tmp 'trailing.json'
$badBackup = Join-Path $tmp 'bad-backup.sqlite3'
$missingDb = Join-Path $tmp 'no-such.sqlite3'
$missingFile = Join-Path $tmp 'no-such-import.json'

Set-Content -LiteralPath $importJson -Encoding utf8 -Value '{"format":"tbpp-prompt-library","version":1,"prompts":[{"title":"QA 合成提示词一","content":"合成正文一","category":"QA","tags":["qa","smoke"],"favorite":true},{"title":"QA 合成提示词二","content":"合成正文二"}]}'
Set-Content -LiteralPath $reimportJson -Encoding utf8 -Value '{"format":"tbpp-prompt-library","version":1,"prompts":[{"title":"QA 合成提示词一","content":"覆盖后的合成正文","category":"QA"}]}'
Set-Content -LiteralPath $badJson -Encoding utf8 -Value '{bad json'
Set-Content -LiteralPath $trailingJson -Encoding utf8 -Value '[] trailing'
Set-Content -LiteralPath $badBackup -Encoding utf8 -Value 'not a sqlite backup'

function Run-PromptCheck {
    param([string]$Name, [string[]]$Arguments, [int[]]$ExitCodes, [string[]]$Contains = @(), [string[]]$NotContains = @(), [string]$Expected)
    $info = Invoke-Cli -Exe $PromptExe -Arguments $Arguments
    $ok = Test-Expected -Info $info -ExitCodes $ExitCodes -Contains $Contains -NotContains $NotContains
    $cmdDisplay = ($exeRel + ' ' + (Join-ArgLine $Arguments)).Replace((Get-RelPath $tmp), '<tmp>')
    Add-Result -Area 'prompt-cli' -Name $Name -Command $cmdDisplay -Expected $Expected -Passed $ok -Detail (Get-ResultDetail $info) -Evidence ((Get-RelPath $info.OutFile) + '; ' + (Get-RelPath $info.ErrFile))
    return $info
}

# --selftest / --help
Run-PromptCheck -Name 'selftest' -Arguments @('--selftest') -ExitCodes @(0) -Contains @('RESULT selftest', 'fail=0') -Expected 'exit 0, fail=0' | Out-Null
$helpInfo = Run-PromptCheck -Name 'help' -Arguments @('--help') -ExitCodes @(0) -Contains @('--import', '--selftest', '退出码') -Expected 'exit 0 usage text'

# Failure paths
Run-PromptCheck -Name 'unknown-arg' -Arguments @('--bogus') -ExitCodes @(2) -Contains @('未知参数') -Expected 'exit 2 argument error' | Out-Null
Run-PromptCheck -Name 'import-missing-file' -Arguments @('--import', $missingFile, '--db', $db) -ExitCodes @(1) -Contains @('导入文件不存在') -Expected 'exit 1 missing import file' | Out-Null
Run-PromptCheck -Name 'import-bad-json' -Arguments @('--import', $badJson, '--db', $db) -ExitCodes @(1) -Contains @('不是有效的 JSON') -Expected 'exit 1 malformed JSON' | Out-Null
Run-PromptCheck -Name 'import-trailing-json' -Arguments @('--import', $trailingJson, '--db', $db) -ExitCodes @(1) -Contains @('多余内容') -Expected 'exit 1 trailing content' | Out-Null
Run-PromptCheck -Name 'export-missing-db' -Arguments @('--export', $exportJson, '--db', $missingDb) -ExitCodes @(1) -Contains @('数据库不存在') -Expected 'exit 1 missing database' | Out-Null
Run-PromptCheck -Name 'backup-missing-db' -Arguments @('--backup', $backupFile, '--db', $missingDb) -ExitCodes @(1) -Contains @('数据库不存在') -Expected 'exit 1 missing database' | Out-Null

# Valid round trip (explicit temp DB only)
Run-PromptCheck -Name 'import-valid' -Arguments @('--import', $importJson, '--db', $db) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
$expInfo = Run-PromptCheck -Name 'export-valid' -Arguments @('--export', $exportJson, '--db', $db) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
$expText = if (Test-Path -LiteralPath $exportJson) { Get-Content -LiteralPath $exportJson -Raw -Encoding utf8 } else { '' }
$rtOk = ($expText -like '*QA 合成提示词一*') -and ($expText -like '*合成正文一*')
$exportDisplay = (Get-RelPath $exportJson).Replace((Get-RelPath $tmp), '<tmp>')
Add-Result -Area 'prompt-cli' -Name 'roundtrip-content' -Command "Get-Content $exportDisplay" -Expected 'export contains imported title/content' -Passed $rtOk -Detail ("exported=$($expText.Length) chars containsTitle=$($expText -like '*QA 合成提示词一*')") -Evidence (Get-RelPath $exportJson)
Run-PromptCheck -Name 'import-conflict-skip' -Arguments @('--import', $reimportJson, '--on-conflict', 'skip', '--db', $db) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
Run-PromptCheck -Name 'import-conflict-duplicate' -Arguments @('--import', $reimportJson, '--on-conflict', 'duplicate', '--db', $db) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
Run-PromptCheck -Name 'backup-valid' -Arguments @('--backup', $backupFile, '--db', $db) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
$backupOk = (Test-Path -LiteralPath $backupFile) -and ((Get-Item -LiteralPath $backupFile).Length -gt 0)
Add-Result -Area 'prompt-cli' -Name 'backup-file' -Command "backup $backupFile" -Expected 'backup file exists and non-empty' -Passed $backupOk -Detail ("exists=$(Test-Path -LiteralPath $backupFile) size=$(if (Test-Path -LiteralPath $backupFile) { (Get-Item -LiteralPath $backupFile).Length } else { 0 })") -Evidence ''
Run-PromptCheck -Name 'restore-bad-backup' -Arguments @('--restore', $badBackup, '--db', (Join-Path $tmp 'restore-target.sqlite3')) -ExitCodes @(1) -Contains @('校验失败') -Expected 'exit 1 corrupt backup rejected' | Out-Null
$restoreDb = Join-Path $tmp 'restore-target.sqlite3'
Run-PromptCheck -Name 'restore-valid' -Arguments @('--restore', $backupFile, '--db', $restoreDb) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
$restoreExport = Join-Path $tmp 'restore-export.json'
$restExp = Run-PromptCheck -Name 'restore-export' -Arguments @('--export', $restoreExport, '--db', $restoreDb) -ExitCodes @(0) -Expected 'exit 0' | Out-Null
$restText = if (Test-Path -LiteralPath $restoreExport) { Get-Content -LiteralPath $restoreExport -Raw -Encoding utf8 } else { '' }
Add-Result -Area 'prompt-cli' -Name 'restore-content' -Command 'export after restore' -Expected 'restored DB contains original prompt' -Passed ($restText -like '*QA 合成提示词一*') -Detail ("restoredExportChars=$($restText.Length)") -Evidence (Get-RelPath $restoreExport)

# Missing executable path: the harness must surface a controlled launch failure, not crash.
$missingInfo = Invoke-Cli -Exe (Join-Path $tmp 'NoSuchTool.exe') -Arguments @('--help') -Timeout 15
$missingControlled = (-not $missingInfo.TimedOut) -and ($missingInfo.ExitCode -eq $null) -and [bool]$missingInfo.LaunchError
Add-Result -Area 'prompt-cli' -Name 'missing-exe' -Command '<tmp>/NoSuchTool.exe --help' -Expected 'controlled launch error, no hang' -Passed $missingControlled -Detail ("launchError='$($missingInfo.LaunchError)' timedOut=$($missingInfo.TimedOut)") -Evidence ''

# ---------- 2. Prompt store tests ----------
if (-not $SkipPromptTests) {
    $log = Join-Path $stdoutDir 'prompt-run-tests.log'
    try {
        & pwsh -NoProfile -File (Join-Path $Root 'tests\prompt\run_tests.ps1') 2>&1 | Tee-Object -FilePath $log | Out-Null
        $code = $LASTEXITCODE
    } catch { $code = -1; ($_ | Out-String) | Add-Content -LiteralPath $log -Encoding utf8 }
    $text = if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Raw -Encoding utf8 } else { '' }
    $hasFail = ($text -match 'fail=([1-9]\d*)') -or ($text -cmatch '\bFAIL(ED|URE)?\b')
    $resultLine = [regex]::Match($text, 'RESULT pass=(\d+) fail=(\d+)')
    $ok = ($code -eq 0) -and ($resultLine.Success) -and ($resultLine.Groups[2].Value -eq '0') -and (-not $hasFail)
    $last = (($text -split '\r?\n' | Where-Object { $_.Trim() } | Select-Object -Last 1) -replace '\s+', ' ')
    Add-Result -Area 'prompt-tests' -Name 'PromptStoreTests' -Command 'tests/prompt/run_tests.ps1' -Expected 'exit 0, pass=N fail=0' -Passed $ok -Detail "exit=$code last='$last'" -Evidence (Get-RelPath $log)
}

# ---------- 3. Sensor tests ----------
if (-not $SkipSensorTests) {
    $sensorArgLine = 'tests/sensors/run_tests.ps1 -BuildDir <BuildDir>/sensors' + $(if ($SkipSensorHelperSmoke) { ' -SkipHelper' } else { '' })
    $args = @('-NoProfile', '-File', (Join-Path $Root 'tests\sensors\run_tests.ps1'), '-BuildDir', (Join-Path $BuildDir 'sensors'))
    if ($SkipSensorHelperSmoke) { $args += '-SkipHelper' }
    if ($HelperExe) { $args += @('-HelperExe',(Resolve-Path -LiteralPath $HelperExe).Path) }
    $logs = New-Object System.Collections.Generic.List[string]
    $failedLast = ''
    $ok = $false
    $code = -1
    $text = ''
    $attempts = 0
    for ($attempt = 0; $attempt -le $SensorRetry; $attempt++) {
        $attempts = $attempt + 1
        $logName = if ($attempt -eq 0) { 'sensors-run-tests.log' } else { "sensors-run-tests.attempt$($attempt + 1).log" }
        $log = Join-Path $stdoutDir $logName
        $logs.Add((Get-RelPath $log))
        try {
            & pwsh @args 2>&1 | Tee-Object -FilePath $log | Out-Null
            $code = $LASTEXITCODE
        } catch { $code = -1; ($_ | Out-String) | Add-Content -LiteralPath $log -Encoding utf8 }
        $text = if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Raw -Encoding utf8 } else { '' }
        $ok = ($code -eq 0) -and ($text -match 'ALL TESTS PASSED')
        if ($ok) { break }
        $failedLast = (($text -split '\r?\n' | Where-Object { $_ -match 'FAILED:|FAILED\b' } | Select-Object -First 2) -join ' ')
        Write-Host "[attempt $attempts] sensor suite failed: $failedLast"
    }
    $helperRan = $text -match '== helper smoke:'
    $helperSkipped = $text -match 'helper smoke skipped'
    if ($HelperExe -and !$helperRan) { $ok = $false }
    $helperState = if ($helperRan) { 'ran' } elseif ($helperSkipped) { 'skipped-no-helper-exe' } else { 'unknown' }
    $last = (($text -split '\r?\n' | Where-Object { $_.Trim() } | Select-Object -Last 1) -replace '\s+', ' ')
    $flakyNote = if ($ok -and $attempts -gt 1) { "; FLAKY: failed attempt(s) before passing ($failedLast)" } else { '' }
    Add-Result -Area 'sensor-tests' -Name 'sensor-suite' -Command $sensorArgLine -Expected 'exit 0, ALL TESTS PASSED' -Passed $ok -Flaky:($ok -and $attempts -gt 1) -Detail "attempts=$attempts exit=$code last='$last' helperSmoke=$helperState$flakyNote" -Evidence ($logs -join '; ')
    if ($SensorRetry -gt 0) {
        $passedRetry = $ok -and $attempts -gt 1
        Add-Result -Area 'sensor-tests' -Name 'sensor-suite-flakiness-note' -Command '(informational)' -Expected 'stable exit 0 on first attempt' -Passed $true -Flaky:$passedRetry -Detail $(if ($passedRetry) { "首次失败、重试通过：$failedLast（已知上游 pdh_lazy_test 首次采样抖动，见 QA-Review.md）" } else { '首次即通过' }) -Evidence ($logs[0])
    }
}

# ---------- Report ----------
$passed = @($results | Where-Object Passed).Count
$failed = @($results | Where-Object { -not $_.Passed }).Count
$flaky = @($results | Where-Object { $_.Passed -and $_.Flaky }).Count
$summary = [pscustomobject]@{
    generatedAt = (Get-Date).ToString('o')
    root        = $Root
    promptExe   = $PromptExe
    promptSha256 = $exeHash
    passed      = $passed
    failed      = $failed
    flakyPassed = $flaky
    results     = $results
}
[System.IO.File]::WriteAllText((Join-Path $OutputDir 'results.json'), ($summary | ConvertTo-Json -Depth 6), [System.Text.UTF8Encoding]::new($false))

$md = New-Object System.Collections.Generic.List[string]
$md.Add('# Verify-Cli 运行报告')
$md.Add('')
$md.Add("- 时间: $($summary.generatedAt)")
$md.Add("- PromptLibrary.exe: ``$(Get-RelPath $PromptExe)`` (SHA256 ``$exeHash``)")
$md.Add("- 结果: 通过 $passed / 失败 $failed（其中经重试才通过/带已知抖动标记 $flaky）")
$md.Add('')
$md.Add('| 区域 | 检查 | 结果 | 期望 | 实测 | 证据 |')
$md.Add('| --- | --- | --- | --- | --- | --- |')
foreach ($r in $results) {
    $d = ($r.Detail -replace '\|', '\|' -replace '\r?\n', ' ')
    $st = if ($r.Passed -and $r.Flaky) { '通过(重试后/抖动)' } elseif ($r.Passed) { '通过' } else { '失败' }
    $md.Add("| $($r.Area) | $($r.Name) | $st | $($r.Expected -replace '\|', '\|') | $d | $($r.Evidence) |")
}
[System.IO.File]::WriteAllLines((Join-Path $OutputDir 'report.md'), $md, [System.Text.UTF8Encoding]::new($false))

Write-Host "RESULT passed=$passed failed=$failed flaky=$flaky report=$(Get-RelPath (Join-Path $OutputDir 'report.md'))"
if ($failed -gt 0) { exit 1 } else { exit 0 }
