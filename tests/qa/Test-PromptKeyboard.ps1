#Requires -Version 7
<#
.SYNOPSIS
  提示词库纯键盘全流程实测（隔离数据库，合成数据）。
.DESCRIPTION
  通过真实键盘输入（keybd_event + SendInput Unicode）验证：
  Ctrl+F 聚焦搜索并过滤；Ctrl+N 新建并聚焦标题；Tab 遍历标题/分类/标签/编辑框等控件；
  键盘填写分类/标签/多行正文；Ctrl+S 保存；导出核对标题/分类/标签/多行正文；
  Tab 顺序包含保存/删除/复制按钮；结束后关闭进程且无残留。输出 report.md / results.json。
#>
param(
    [string]$OutDir = 'artifacts\\supp-tests\\prompt-keyboard',
    [string]$PromptExe = 'Bin\\x64\\Release\\PromptLibrary.exe',
    [int]$WaitWindowMs = 15000
)
$ErrorActionPreference = 'Stop'
$out = [IO.Path]::GetFullPath((Join-Path (Get-Location).Path $OutDir))
$work = Join-Path $out 'work'
if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
New-Item -ItemType Directory -Path $work -Force | Out-Null

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class KbNative
{
    [StructLayout(LayoutKind.Sequential)] public struct GUITHREADINFO { public int cbSize; public uint flags; public IntPtr hwndActive, hwndFocus, hwndCapture, hwndMenuOwner, hwndMoveSize, hwndCaret; public RECT rcCaret; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int left, top, right, bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct KEYBDINPUT { public ushort wVk; public ushort wScan; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Explicit)] public struct INPUTUNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public INPUTUNION U; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
    public static IntPtr FindPromptWindow() { return FindWindowW("TBPPPromptLibraryWnd", null); }
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void SwitchToThisWindow(IntPtr h, bool altTab);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll", SetLastError = true)] public static extern uint SendInput(uint n, INPUT[] inputs, int size);
    [DllImport("user32.dll")] public static extern IntPtr GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool GetGUIThreadInfo(uint tid, ref GUITHREADINFO gti);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, StringBuilder l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);

    const uint KEYUP = 2, SCAN = 8, UNICODE = 4;
    public static void KeyDown(byte vk) { keybd_event(vk, 0, 0, UIntPtr.Zero); }
    public static void KeyUp(byte vk) { keybd_event(vk, 0, KEYUP, UIntPtr.Zero); }
    public static void Tap(byte vk) { KeyDown(vk); System.Threading.Thread.Sleep(40); KeyUp(vk); }
    public static void Ctrl(byte vk) { KeyDown(0x11); System.Threading.Thread.Sleep(40); Tap(vk); System.Threading.Thread.Sleep(40); KeyUp(0x11); }
    public static void TypeUnicode(string s)
    {
        foreach (char ch in s)
        {
            INPUT[] a = new INPUT[2];
            a[0].type = 1; a[0].U.ki.wVk = 0; a[0].U.ki.wScan = ch; a[0].U.ki.dwFlags = UNICODE;
            a[1].type = 1; a[1].U.ki.wVk = 0; a[1].U.ki.wScan = ch; a[1].U.ki.dwFlags = UNICODE | KEYUP;
            SendInput(2, a, Marshal.SizeOf(typeof(INPUT)));
            System.Threading.Thread.Sleep(12);
        }
    }
    public static IntPtr FocusWindow()
    {
        GUITHREADINFO g = new GUITHREADINFO(); g.cbSize = Marshal.SizeOf(typeof(GUITHREADINFO));
        if (!GetGUIThreadInfo(0, ref g)) return IntPtr.Zero;
        return g.hwndFocus;
    }
    public static int ListCount(IntPtr main, int ctrlId)
    {
        IntPtr h = GetDlgItem(main, ctrlId);
        if (h == IntPtr.Zero) return -1;
        return (int)SendMessageW(h, 0x018B, IntPtr.Zero, IntPtr.Zero); // LB_GETCOUNT
    }
    public static string ReadText(IntPtr main, int ctrlId)
    {
        IntPtr h = GetDlgItem(main, ctrlId);
        if (h == IntPtr.Zero) return "";
        var sb = new StringBuilder(8192);
        SendMessageW(h, 0x000D, (IntPtr)8192, sb); // WM_GETTEXT（跨进程）
        return sb.ToString();
    }
}
'@

$script:checks = [System.Collections.Generic.List[object]]::new()
function Add-Check([string]$id, [bool]$pass, [string]$detail = '') {
    $script:checks.Add([ordered]@{ id = $id; pass = [bool]$pass; detail = $detail })
    Write-Host ("{0} {1} {2}" -f $(if ($pass) { 'PASS' } else { 'FAIL' }), $id, $detail)
}
$log = [System.Collections.Generic.List[string]]::new()
function Log([string]$s) { $log.Add("$((Get-Date).ToString('HH:mm:ss.fff')) $s") }

# 种子数据（仅合成）：三条，其中仅一条含“苹果”
$seed = [ordered]@{
    format = 'tbpp-prompt-library'; version = 1; exportedAt = 0
    prompts = @(
        [ordered]@{ title = '苹果发布观察'; content = "这是合成内容：关于苹果的测试条目。"; category = '资讯'; tags = @('合成', '水果'); favorite = $false },
        [ordered]@{ title = '香蕉记录'; content = "这是合成内容：关于香蕉的测试条目。"; category = '资讯'; tags = @('合成'); favorite = $false },
        [ordered]@{ title = '橘子清单'; content = "这是合成内容：关于橘子的测试条目。"; category = '生活'; tags = @('合成'); favorite = $false }
    )
}
$seedPath = Join-Path $work 'seed.json'
$seed | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $seedPath -Encoding utf8
$db = Join-Path $work 'keyboard.sqlite3'
$promptFull = (Resolve-Path -LiteralPath $PromptExe).Path
$exeSha = (Get-FileHash -LiteralPath $promptFull -Algorithm SHA256).Hash

function Invoke-Cli([string[]]$argList, [int]$timeoutMs = 20000) {
    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $promptFull; $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $psi.Arguments = ($argList | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
    $psi.WorkingDirectory = $work
    $p = [System.Diagnostics.Process]::Start($psi)
    if (-not $p.WaitForExit($timeoutMs)) { try { $p.Kill($true) } catch {} ; return @{ exit = -999; out = ''; err = 'timeout'; timedOut = $true } }
    $stdout = $p.StandardOutput.ReadToEnd(); $stderr = $p.StandardError.ReadToEnd()
    return @{ exit = $p.ExitCode; out = $stdout.Trim(); err = $stderr.Trim(); timedOut = $false }
}

$r = Invoke-Cli @('--import', $seedPath, '--db', $db)
Add-Check 'seed-import-exit0' ($r.exit -eq 0) "exit=$($r.exit) msg=$((($r.err + ' ' + $r.out) -replace '\s+', ' ').Substring(0, [Math]::Min(100, (($r.err + ' ' + $r.out) -replace '\s+', ' ').Length)))"

$proc = Start-Process -FilePath $promptFull -ArgumentList @('--db', "`"$db`"") -PassThru
try {
    $hwnd = [IntPtr]::Zero
    for ($i = 0; $i -lt [Math]::Ceiling($WaitWindowMs / 100); $i++) {
        $hwnd = [KbNative]::FindPromptWindow()
        if ($hwnd -ne [IntPtr]::Zero -and [KbNative]::IsWindowVisible($hwnd)) { break }
        Start-Sleep -Milliseconds 100
    }
    Add-Check 'gui-window-visible' ($hwnd -ne [IntPtr]::Zero -and [KbNative]::IsWindowVisible($hwnd)) "hwnd=0x$($hwnd.ToString('X')) pid=$($proc.Id)"

    # 置前（优先不按 Alt，避免窗口进入菜单模式吞掉首个快捷键）
    [KbNative]::ShowWindow($hwnd, 5) | Out-Null
    [KbNative]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 500
    if ([KbNative]::GetForegroundWindow() -ne $hwnd) {
        [KbNative]::KeyDown(0x12); [KbNative]::SetForegroundWindow($hwnd) | Out-Null; [KbNative]::KeyUp(0x12)
        Start-Sleep -Milliseconds 400
        [KbNative]::Tap(0x1B)   # ESC 退出可能残留的菜单模式
        Start-Sleep -Milliseconds 300
    }
    if ([KbNative]::GetForegroundWindow() -ne $hwnd) { [KbNative]::SwitchToThisWindow($hwnd, $true); Start-Sleep -Milliseconds 500 }
    $fg = [KbNative]::GetForegroundWindow() -eq $hwnd
    Add-Check 'window-foreground' $fg "fg=0x$([KbNative]::GetForegroundWindow().ToString('X'))"

    function Focus-Id {
        $f = [KbNative]::FocusWindow()
        if ($f -eq [IntPtr]::Zero) { return -1 }
        return [KbNative]::GetDlgCtrlID($f)
    }

    # Ctrl+F -> 搜索框 101；输入“苹果”过滤
    [KbNative]::Ctrl(0x46); Start-Sleep -Milliseconds 300
    $fid = Focus-Id
    Add-Check 'ctrl-f-focus-search' ($fid -eq 101) "focusId=$fid"
    $beforeCount = [KbNative]::ListCount($hwnd, 104)
    [KbNative]::TypeUnicode('苹果'); Start-Sleep -Milliseconds 700
    $afterCount = [KbNative]::ListCount($hwnd, 104)
    Add-Check 'search-filter-narrows-list' ($afterCount -eq 1 -and $beforeCount -eq 3) "before=$beforeCount after=$afterCount"

    # Ctrl+N -> 新建并聚焦标题 105
    [KbNative]::Ctrl(0x4E); Start-Sleep -Milliseconds 350
    $fid = Focus-Id
    Add-Check 'ctrl-n-focus-title' ($fid -eq 105) "focusId=$fid"
    $title = '键盘流程测试甲'
    [KbNative]::TypeUnicode($title); Start-Sleep -Milliseconds 200
    $titleRead = [KbNative]::ReadText($hwnd, 105)
    Add-Check 'keyboard-title-typed' ($titleRead -eq $title) "read=[$titleRead]"

    # Tab 遍历：遇到分类(106)/标签(107)/编辑框(111)时填写；记录完整序列（最多 26 次）
    $seq = [System.Collections.Generic.List[int]]::new()
    $typedCategory = $false; $typedTags = $false; $typedContent = $false
    for ($t = 0; $t -lt 26; $t++) {
        [KbNative]::Tap(0x09); Start-Sleep -Milliseconds 150
        $id = Focus-Id
        $seq.Add($id)
        if ($id -eq 106 -and -not $typedCategory) { [KbNative]::TypeUnicode('键盘分类'); $typedCategory = $true; Start-Sleep -Milliseconds 100 }
        elseif ($id -eq 107 -and -not $typedTags) { [KbNative]::TypeUnicode('键盘标签'); $typedTags = $true; Start-Sleep -Milliseconds 100 }
        elseif ($id -eq 111 -and -not $typedContent) {
            [KbNative]::TypeUnicode('第一行键盘输入'); [KbNative]::Tap(0x0D); [KbNative]::TypeUnicode('第二行变量{name}逐字输入')
            $typedContent = $true; Start-Sleep -Milliseconds 150
            [KbNative]::Ctrl(0x53); Start-Sleep -Milliseconds 1800   # Ctrl+S 保存
        }
        if ($typedCategory -and $typedTags -and $typedContent -and $t -ge 20) { break }
    }
    $seqText = ($seq -join ',')
    Add-Check 'tab-sequence-has-category-tags-editor' ($seq -contains 106 -and $seq -contains 107 -and $seq -contains 111) "seq=$seqText"
    Add-Check 'keyboard-typed-category-tags-content' ($typedCategory -and $typedTags -and $typedContent) "category=$typedCategory tags=$typedTags content=$typedContent"
    Add-Check 'tab-sequence-reaches-save-copy-buttons' (($seq -contains 113) -and ($seq -contains 115)) "seq=$seqText"
    $editorRead = [KbNative]::ReadText($hwnd, 111)
    Add-Check 'keyboard-editor-multiline' (($editorRead -match '第一行键盘输入') -and ($editorRead -match '第二行变量\{name\}逐字输入') -and ($editorRead -match '[\r\n]')) "editorLen=$($editorRead.Length)"

    Start-Sleep -Milliseconds 600
    # 导出核对
    $expPath = Join-Path $work 'export-keyboard.json'
    $re = Invoke-Cli @('--export', $expPath, '--db', $db)
    Add-Check 'export-exit0' ($re.exit -eq 0 -and (Test-Path -LiteralPath $expPath)) "exit=$($re.exit)"
    $ej = Get-Content -LiteralPath $expPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $item = @($ej.prompts | Where-Object { $_.title -eq $title })
    $found = $item.Count -eq 1
    Add-Check 'saved-title-found' $found "count=$($item.Count) total=$(@($ej.prompts).Count)"
    if ($found) {
        $it = $item[0]
        $contentOk = ($it.content -match '第一行键盘输入') -and ($it.content -match "`n第二行变量\{name\}逐字输入") -or (($it.content -match '第一行键盘输入') -and ($it.content -match '第二行变量\{name\}逐字输入') -and ($it.content -match '[\r\n]'))
        Add-Check 'saved-content-multiline-and-literal-vars' $contentOk "contentLen=$($it.content.Length) hasCRLF=$($it.content -match '[\r\n]')"
        Add-Check 'saved-category' ("$($it.category)" -eq '键盘分类') "category=$($it.category)"
        $tags = @($it.tags | ForEach-Object { "$_" })
        Add-Check 'saved-tags' ($tags -contains '键盘标签') "tags=$($tags -join '/')"
    } else {
        Add-Check 'saved-content-multiline-and-literal-vars' $false 'title-not-found'
        Add-Check 'saved-category' $false 'title-not-found'
        Add-Check 'saved-tags' $false 'title-not-found'
    }

    # 阶段 2：键盘搜索定位已保存项 → Tab 到列表 → Down 选中 → Tab 应能到达删除按钮(114)
    [KbNative]::Ctrl(0x46); Start-Sleep -Milliseconds 250
    [KbNative]::Ctrl(0x41); [KbNative]::TypeUnicode($title); Start-Sleep -Milliseconds 600
    $filtered = [KbNative]::ListCount($hwnd, 104)
    for ($t = 0; $t -lt 16 -and (Focus-Id) -ne 104; $t++) {
        [KbNative]::Tap(0x09)
        Start-Sleep -Milliseconds 130
    }
    $listFocus = Focus-Id
    [KbNative]::Tap(0x28); Start-Sleep -Milliseconds 250
    [KbNative]::Ctrl(0x45); Start-Sleep -Milliseconds 250   # Ctrl+E 编辑
    $seq2 = [System.Collections.Generic.List[int]]::new()
    for ($t = 0; $t -lt 22; $t++) {
        [KbNative]::Tap(0x09); Start-Sleep -Milliseconds 130
        $id = Focus-Id; $seq2.Add($id)
        if ($id -eq 114) { break }
    }
    Add-Check 'keyboard-select-enables-delete-tabstop' (($filtered -eq 1) -and ($listFocus -eq 104) -and ($seq2 -contains 114)) "filtered=$filtered listFocus=$listFocus seq2=$($seq2 -join ',')"

    # 关闭窗口并等进程退出
    [KbNative]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null  # WM_CLOSE
    $exited = $proc.WaitForExit(8000)
    if (-not $exited) { try { $proc.Kill($true) } catch {} }
    Start-Sleep -Milliseconds 300
    $left = @(Get-Process -Id $proc.Id -ErrorAction SilentlyContinue).Count
    Add-Check 'wm-close-exits-cleanly' ($exited -and $left -eq 0) "exited=$exited leftover=$left"
}
finally {
    if (-not $proc.HasExited) { try { $proc.Kill($true) } catch {} }
}

$allPass = @($script:checks | Where-Object { -not $_.pass }).Count -eq 0
$results = [ordered]@{
    startedAt = (Get-Date).ToString('o'); script = 'tests/qa/Test-PromptKeyboard.ps1'
    promptExe = $promptFull; promptExeSha256 = $exeSha; allPass = $allPass
    checks = $script:checks; synthetic = [ordered]@{ title = '键盘流程测试甲'; category = '键盘分类'; tags = @('键盘标签'); seedCount = 3 }
}
$results | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $out 'results.json') -Encoding utf8
$log | Set-Content -LiteralPath (Join-Path $out 'run.log') -Encoding utf8
$md = [System.Collections.Generic.List[string]]::new()
$md.Add('# 提示词库纯键盘全流程实测（合成数据）'); $md.Add('')
$md.Add("- 时间：$((Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))")
$md.Add("- PromptLibrary.exe SHA256：``$exeSha``")
$md.Add('- 脚本：`tests/qa/Test-PromptKeyboard.ps1`；原始日志：`run.log`；结果：`results.json`')
$md.Add("- 结论：**$(if ($allPass) { '全部通过' } else { '存在失败项' })（$(@($script:checks | Where-Object pass).Count)/$($script:checks.Count)）**")
$md.Add(''); $md.Add('| 检查 | 结果 | 摘要 |'); $md.Add('|---|---|---|')
foreach ($c in $script:checks) { $md.Add("| $($c.id) | $(if ($c.pass) { 'PASS' } else { 'FAIL' }) | $((($c.detail + '') -replace '\|', '/').Substring(0, [Math]::Min(140, (($c.detail + '') -replace '\|', '/').Length))) |") }
$md.Add(''); $md.Add('说明：通过 `keybd_event`（修饰键/Tab/Enter）与 `SendInput`（Unicode 字符）向置前的真实窗口输入；数据库与提示词均为合成内容，隔离 `--db`；未使用剪贴板。')
$md | Set-Content -LiteralPath (Join-Path $out 'report.md') -Encoding utf8
Write-Host ("ALLPASS={0} checks={1}" -f $allPass, $script:checks.Count)
if (-not $allPass) { exit 1 }
