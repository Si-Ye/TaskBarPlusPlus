#Requires -Version 7
<#
.SYNOPSIS
  提示词库异常结束/锁库/损坏/不可写路径/备份恢复真实进程验证（仅使用合成数据，日志不含正文）。
.DESCRIPTION
  使用隔离 --db 路径，先检查无 PromptLibrary 进程（避免单实例串扰），所有步骤写 report.md/results.json。
  步骤：合成数据导入导出 -> GUI 打开后强制结束进程 -> 导出比对/备份/恢复比对 -> 独占锁库 -> 损坏库 -> 不可写路径。
  注意：步骤 2 会结束被测试的 PromptLibrary 进程（仅限本次启动的 PID）。
#>
param(
    [string]$OutDir = 'artifacts\\supp-tests\\prompt-abnormal',
    [string]$PromptExe = 'Bin\\x64\\Release\\PromptLibrary.exe',
    [int]$WaitWindowMs = 15000
)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class PromptAbnNative
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder sb, int max);
    public static string WinTitle(IntPtr h) { var sb = new StringBuilder(256); GetWindowTextW(h, sb, 256); return sb.ToString(); }
    public static string WinClass(IntPtr h) { var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString(); }
    public static IntPtr FindPromptWindow() { return FindWindowW("TBPPPromptLibraryWnd", null); }
}
'@
$repo = (Get-Location).Path
$exe = (Resolve-Path -LiteralPath $PromptExe).Path
$outFull = [IO.Path]::GetFullPath((Join-Path $repo $OutDir))
New-Item -ItemType Directory -Force -Path $outFull | Out-Null
$logPath = Join-Path $outFull 'run.log'
$utf8 = [Text.UTF8Encoding]::new($false)
function Log([string]$m) { $line = "[$(Get-Date -Format 'HH:mm:ss.fff')] $m"; [IO.File]::AppendAllText($logPath, $line + "`r`n", $utf8); Write-Host $line }
$script:checks = @()
function Add-Check([string]$id, [bool]$ok, [string]$detail) {
    $script:checks += [pscustomobject]@{ id = $id; pass = $ok; detail = $detail }
    Log ("CHECK {0} pass={1} {2}" -f $id, $ok, $detail)
}
function Sha256File([string]$p) { if (Test-Path -LiteralPath $p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash } else { $null } }

$existing = @(Get-Process -Name PromptLibrary -ErrorAction SilentlyContinue)
if ($existing.Count -gt 0) { throw "存在 PromptLibrary 进程（$($existing.Id -join ',')），请等待其结束（例如 soak）后再运行本脚本，避免单实例串扰" }

function Invoke-Cli {
    param([string[]]$CliArgs, [int]$TimeoutMs = 30000)
    $stdout = [IO.Path]::GetTempFileName(); $stderr = [IO.Path]::GetTempFileName()
    try {
        $p = Start-Process -FilePath $exe -ArgumentList $CliArgs -PassThru -NoNewWindow -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $finished = $p.WaitForExit($TimeoutMs)
        if (-not $finished) { try { $p.Kill() } catch {}; return [pscustomobject]@{ exit = -99; timedOut = $true; out = ''; err = 'timeout' } }
        $p.WaitForExit()
        $o = [IO.File]::ReadAllText($stdout); $e = [IO.File]::ReadAllText($stderr)
        return [pscustomobject]@{ exit = $p.ExitCode; timedOut = $false; out = $o.Trim(); err = $e.Trim() }
    } finally { Remove-Item -LiteralPath $stdout,$stderr -Force -ErrorAction SilentlyContinue }
}

function Read-Prompts([string]$jsonPath) {
    $doc = Get-Content -LiteralPath $jsonPath -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($doc.format -ne 'tbpp-prompt-library') { throw "unexpected export format: $($doc.format)" }
    return @($doc.prompts)
}
function Sig-Prompt($p) {
    # 仅用于比对，不输出正文
    $fields = @([string]$p.title, [string]$p.content, [string]$p.category, (@($p.tags) -join '|'), [string]$p.favorite, [string]$p.sourceApp, [string]$p.id)
    return ($fields -join [char]1)
}
function Compare-PromptSets([object[]]$a, [object[]]$b) {
    $diffs = @()
    if ($a.Count -ne $b.Count) { $diffs += "count=$($a.Count) vs $($b.Count)" }
    $sa = @($a | ForEach-Object { Sig-Prompt $_ } | Sort-Object)
    $sb = @($b | ForEach-Object { Sig-Prompt $_ } | Sort-Object)
    $n = [Math]::Min($sa.Count, $sb.Count)
    for ($i = 0; $i -lt $n; $i++) {
        if ($sa[$i] -cne $sb[$i]) {
            # 只记差异字段序号与长度，不泄露正文
            $fa = $sa[$i] -split [char]1; $fb = $sb[$i] -split [char]1
            $which = @()
            for ($k = 0; $k -lt [Math]::Max($fa.Count, $fb.Count); $k++) {
                $va = if ($k -lt $fa.Count) { [string]$fa[$k] } else { '' }
                $vb = if ($k -lt $fb.Count) { [string]$fb[$k] } else { '' }
                if ($va -cne $vb) { $which += "field$k(len $($va.Length) vs $($vb.Length))" }
            }
            $diffs += "item${i}:" + ($which -join ',')
        }
    }
    return [pscustomobject]@{ equal = ($diffs.Count -eq 0); diffs = @($diffs) }
}

$work = Join-Path $outFull 'work'
if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null
$db = Join-Path $work 'crash.db'
$synthetic = Join-Path $work 'synthetic-import.json'
$longText = ('这是一段用于验证长文本与多行保存的合成中文内容，包含变量 {date} 与转义 {{title}} 以及百分号 100% 和 XML 标签 <item attr="v">。' + "`r`n" + '第二行 CRLF；第三行包含 emoji 😀 与组合字符 e' + [char]0x0301 + '；' + "`r`n" + '第四行结束。') * 6
$obj = [ordered]@{
    format = 'tbpp-prompt-library'; version = 1; exportedAt = (Get-Date).ToString('o')
    prompts = @(
        [ordered]@{ title = '合成-长文本多行'; content = $longText; category = '工作'; tags = @('测试','中文','长文本'); favorite = $false; sourceApp = 'PromptLibrary' },
        [ordered]@{ title = '合成-收藏与变量'; content = "总结 {date} 的会议要点：`r`n- 一`r`n- 二`r`n- 三`r`n变量字面量 {{title}} 保留"; category = '会议'; tags = @('模板','会议'); favorite = $true; sourceApp = 'PromptLibrary' },
        [ordered]@{ title = '合成-英文与符号'; content = "Line1`r`nLine2 tabs`tand emoji 🚀 backslash \ quote `" end"; category = '默认'; tags = @('英文'); favorite = $false; sourceApp = 'PromptLibrary' }
    )
}
[IO.File]::WriteAllText($synthetic, ($obj | ConvertTo-Json -Depth 6), $utf8)

# 1) 导入导出
$r = Invoke-Cli @('--import', $synthetic, '--db', $db)
Add-Check 'import-exit0' ($r.exit -eq 0) "exit=$($r.exit) outLen=$($r.out.Length) errLen=$($r.err.Length)"
$exp1 = Join-Path $work 'export-1.json'
$r = Invoke-Cli @('--export', $exp1, '--db', $db)
Add-Check 'export1-exit0' ($r.exit -eq 0 -and (Test-Path -LiteralPath $exp1)) "exit=$($r.exit) exists=$(Test-Path -LiteralPath $exp1)"
$p1 = if (Test-Path -LiteralPath $exp1) { Read-Prompts $exp1 } else { @() }
Add-Check 'imported-count3' ($p1.Count -eq 3) "count=$($p1.Count)"
$hasCRLF = @($p1 | Where-Object { ([string]$_.content).Contains("`r`n") }).Count
$hasEmoji = @($p1 | Where-Object { ([string]$_.content).Contains('😀') -or ([string]$_.content).Contains('🚀') }).Count
$combining = @($p1 | Where-Object { ([string]$_.content).Contains(('e' + [char]0x0301)) }).Count
$varLiteral = @($p1 | Where-Object { ([string]$_.content).Contains('{{title}}') -or ([string]$_.content).Contains('{date}') }).Count
Add-Check 'roundtrip-crlf-emoji-combining-vars' ($hasCRLF -ge 2 -and $hasEmoji -ge 1 -and $combining -ge 1 -and $varLiteral -ge 2) "crlf=$hasCRLF emoji=$hasEmoji combining=$combining vars=$varLiteral"

# 2) GUI 打开（隔离 DB）后强制结束
$gui = Start-Process -FilePath $exe -ArgumentList @('--db', $db) -PassThru
$hwnd = [IntPtr]::Zero; $winAt = -1
$sw = [Diagnostics.Stopwatch]::StartNew()
while ($sw.ElapsedMilliseconds -lt $WaitWindowMs) {
    $hwnd = [PromptAbnNative]::FindPromptWindow()
    if ($hwnd -ne [IntPtr]::Zero -and [PromptAbnNative]::IsWindowVisible($hwnd)) { $winAt = [int]$sw.ElapsedMilliseconds; break }
    if ($gui.HasExited) { break }
    Start-Sleep -Milliseconds 150
}
$cls = if ($hwnd -ne [IntPtr]::Zero) { [PromptAbnNative]::WinClass($hwnd) } else { '' }
$ttl = if ($hwnd -ne [IntPtr]::Zero) { [PromptAbnNative]::WinTitle($hwnd) } else { '' }
Add-Check 'gui-window-visible' ($hwnd -ne [IntPtr]::Zero -and $ttl -eq '提示词库') "hwnd=0x$($hwnd.ToInt64().ToString('X')) cls=$cls titleLen=$($ttl.Length) atMs=$winAt pid=$($gui.Id)"
Start-Sleep -Milliseconds 1500
try { Stop-Process -Id $gui.Id -Force -ErrorAction Stop } catch { Log "kill error: $($_.Exception.Message)" }
Start-Sleep -Milliseconds 800
$still = @(Get-Process -Id $gui.Id -ErrorAction SilentlyContinue).Count
$afterHwnd = [PromptAbnNative]::FindPromptWindow()
Add-Check 'gui-abnormal-terminate' ($still -eq 0) "stillAlive=$still windowAfter=0x$($afterHwnd.ToInt64().ToString('X'))"

# 3) 异常终止后导出与比对 / 备份恢复
$expCrash = Join-Path $work 'export-after-crash.json'
$r = Invoke-Cli @('--export', $expCrash, '--db', $db)
Add-Check 'export-after-crash-exit0' ($r.exit -eq 0 -and (Test-Path -LiteralPath $expCrash)) "exit=$($r.exit) exists=$(Test-Path -LiteralPath $expCrash)"
$pCrash = if (Test-Path -LiteralPath $expCrash) { Read-Prompts $expCrash } else { @() }
$cmp = Compare-PromptSets $p1 $pCrash
Add-Check 'post-crash-content-equal' $cmp.equal ("diffs=" + ($cmp.diffs -join '; '))
$backup = Join-Path $work 'backup.sqlite3'
$r = Invoke-Cli @('--backup', $backup, '--db', $db)
Add-Check 'backup-exit0' ($r.exit -eq 0 -and (Test-Path -LiteralPath $backup)) "exit=$($r.exit) size=$(if (Test-Path -LiteralPath $backup) { (Get-Item -LiteralPath $backup).Length } else { 0 })"
$restoredDb = Join-Path $work 'restored.db'
$r = Invoke-Cli @('--restore', $backup, '--db', $restoredDb)
Add-Check 'restore-exit0' ($r.exit -eq 0) "exit=$($r.exit) out=$($r.out) err=$($r.err)"
$expRestored = Join-Path $work 'export-restored.json'
$r = Invoke-Cli @('--export', $expRestored, '--db', $restoredDb)
$pRestored = if ($r.exit -eq 0 -and (Test-Path -LiteralPath $expRestored)) { Read-Prompts $expRestored } else { @() }
$cmp2 = Compare-PromptSets $p1 $pRestored
Add-Check 'restored-content-equal' ($r.exit -eq 0 -and $cmp2.equal) ("exit=$($r.exit) diffs=" + ($cmp2.diffs -join '; '))

# 4) 独占锁库
$lock = [IO.File]::Open($db, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try {
    $lockedOut = Join-Path $work 'export-locked.json'
    $rLock = Invoke-Cli @('--export', $lockedOut, '--db', $db) -TimeoutMs 20000
    $msg = (($rLock.err + ' ' + $rLock.out) -replace '\s+', ' ').Trim()
    Add-Check 'locked-db-clean-failure' ($rLock.exit -ne 0 -and -not $rLock.timedOut -and -not (Test-Path -LiteralPath $lockedOut)) "exit=$($rLock.exit) timedOut=$($rLock.timedOut) msg=$($msg.Substring(0,[Math]::Min(160,$msg.Length)))"
} finally { $lock.Dispose() }
$r = Invoke-Cli @('--export', $lockedOut, '--db', $db)
Add-Check 'locked-db-recovers' ($r.exit -eq 0) "exit=$($r.exit)"

# 5) 损坏库（不修改文件）
$corrupt = Join-Path $work 'corrupt.db'
[IO.File]::WriteAllBytes($corrupt, [IO.File]::ReadAllBytes($db))
$fs = [IO.File]::Open($corrupt, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try { $garbage = [Text.Encoding]::ASCII.GetBytes('NOT A SQLITE DATABASE - synthetic corruption marker'); $fs.Position = 0; $fs.Write($garbage, 0, $garbage.Length) } finally { $fs.Dispose() }
$hashBefore = Sha256File $corrupt
$corruptOut = Join-Path $work 'export-corrupt.json'
$rCorrupt = Invoke-Cli @('--export', $corruptOut, '--db', $corrupt) -TimeoutMs 20000
$hashAfter = Sha256File $corrupt
$msg = (($rCorrupt.err + ' ' + $rCorrupt.out) -replace '\s+', ' ').Trim()
Add-Check 'corrupt-db-clean-failure' ($rCorrupt.exit -ne 0 -and -not $rCorrupt.timedOut -and -not (Test-Path -LiteralPath $corruptOut)) "exit=$($rCorrupt.exit) timedOut=$($rCorrupt.timedOut) msg=$($msg.Substring(0,[Math]::Min(160,$msg.Length)))"
Add-Check 'corrupt-db-file-unchanged' ($hashBefore -eq $hashAfter) "shaPrefix=$($hashBefore.Substring(0,16))"

# 6) 不可用路径：父路径是普通文件，目录无法创建（库会自动创建缺失的目录，所以这里用文件占位阻断）
$badDb = Join-Path $work 'crash.db\sub\x.db'
$badOut = Join-Path $work 'export-baddir.json'
$rBad = Invoke-Cli @('--import', $synthetic, '--db', $badDb) -TimeoutMs 20000
$msg = (($rBad.err + ' ' + $rBad.out) -replace '\s+', ' ').Trim()
Add-Check 'bad-db-path-clean-failure' ($rBad.exit -ne 0 -and -not $rBad.timedOut) "exit=$($rBad.exit) timedOut=$($rBad.timedOut) msg=$($msg.Substring(0,[Math]::Min(160,$msg.Length)))"

# 7) 清理与残留
$left = @(Get-Process -Name PromptLibrary -ErrorAction SilentlyContinue).Count
Add-Check 'no-leftover-process' ($left -eq 0) "leftover=$left"

$allPass = @($script:checks | Where-Object { -not $_.pass }).Count -eq 0
$results = [ordered]@{
    startedAt = (Get-Date).ToString('o'); script = 'tests/qa/Test-PromptAbnormal.ps1'
    promptExe = $exe; promptExeSha256 = Sha256File $exe
    allPass = $allPass; checks = $script:checks
    synthetic = @{ promptCount = 3; longTextLength = $longText.Length; hasCRLF = $hasCRLF; hasEmoji = $hasEmoji; combining = $combining; variablesLiteral = $varLiteral }
    guiClass = 'TBPPPromptLibraryWnd'; guiPid = $gui.Id
    db = $db
}
[IO.File]::WriteAllText((Join-Path $outFull 'results.json'), ($results | ConvertTo-Json -Depth 8), $utf8)
$md = @()
$md += '# 提示词库异常结束与故障流程实测（合成数据）'
$md += ''
$md += "- 时间：$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"
$md += "- PromptLibrary.exe SHA256：``$($results.promptExeSha256)``"
$md += "- 脚本：``tests/qa/Test-PromptAbnormal.ps1``；原始日志：``run.log``；结果：``results.json``"
$md += "- 结论：**" + $(if ($allPass) { '全部通过' } else { '存在失败项' }) + "（" + @($script:checks | Where-Object { $_.pass }).Count + '/' + $script:checks.Count + "）**"
$md += ''
$md += '| 检查 | 结果 | 摘要（不含正文） |'
$md += '|---|---|---|'
foreach ($c in $script:checks) { $md += "| $($c.id) | $(if ($c.pass) { 'PASS' } else { 'FAIL' }) | $($c.detail -replace '\|','/') |" }
$md += ''
$md += '说明：仅使用合成提示词（长文本、多行、CRLF、中文、emoji、组合字符、变量字面量）；隔离 ``--db``；强制结束仅针对本脚本启动的 PromptLibrary PID；锁库使用独占 FileShare.None，损坏库仅改副本头部，不修改原库/正常库；日志与报告不含提示词正文。'
[IO.File]::WriteAllText((Join-Path $outFull 'report.md'), ($md -join "`r`n"), $utf8)
Write-Output "PROMPT-ABNORMAL allPass=$allPass checks=$(@($script:checks | Where-Object { $_.pass }).Count)/$($script:checks.Count) out=$outFull"
if (-not $allPass) { exit 1 }
