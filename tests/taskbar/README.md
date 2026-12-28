# TaskbarCore 与任务栏安全布局测试

> 1.87.1 的布局、窗口消息和现场数据详见[验收记录](../../evidence/review-1.87.1/验收记录.md)。重跑入口见[测试说明](../qa/README.md)。下文保留此前版本的测试背景。

纯逻辑模块 `TrafficMonitor/TaskbarCore.h|.cpp` 不依赖 MFC/Win32 头，覆盖几何归一化、间隙计算、容量选择（压缩间距→折叠→隐藏）、滞回、探测缓存（TTL/最大过期）、嵌入重试退避与状态转换。

## 1. 单元测试（离线，可随时运行）

```powershell
pwsh -NoProfile -File tests/taskbar/run.ps1
```

脚本用本机 VS 2022 Build Tools 的 `vcvars64.bat` + `cl /std:c++17 /utf-8 /W3` 编译 `TaskbarCore.cpp` 与 `test_core.cpp`，结果在 `%TEMP%\taskbar-core-test\build\test_core.exe`。

2026-12-23 结果：`checks=257 failures=0`，退出码 0（14 组：矩形归一化/双行、间隙计算、居中左右、多行/压缩、滞回、探测缓存、嵌入决策、重试策略、无效输入等）。

## 2. 应用构建（x64 Release (lite)）

```powershell
$repo = 'artifacts\wt\a-taskbar'
$sdk  = 'artifacts\toolchain\x64\Contents\VC\Tools\MSVC\14.44.35207\atlmfc'
$include = Join-Path $sdk 'include'; $lib = Join-Path $sdk 'lib\x64'
$msbuild = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\amd64\MSBuild.exe'
$env:_CL_ = '/MP2'
& $msbuild "$repo\TrafficMonitor_Lite.sln" '/p:Configuration=Release (lite)' /p:Platform=x64 /p:PreferredToolArchitecture=x64 `
  "/p:VC_ATLMFC_IncludePath=$include" "/p:VC_LibraryPath_ATL_x64=$lib" `
  "/p:MFC_KeyFile=$lib\mfcs140u.lib" "/p:ATL_KeyFile=$lib\atls.lib" /m:1 /nologo /v:m `
  "/flp:logfile=artifacts\a-taskbar-build-lite.log;verbosity=normal;encoding=UTF-8"
```

2026-12-23 结果：退出码 0，输出 `artifacts/wt/a-taskbar/Bin/x64/Release (lite)/TrafficMonitor.exe`（日志 `artifacts/a-taskbar-build-lite.log`，0 错误；重建时 78 个均为项目原有警告，新增代码无新告警）。

## 3. 已接入行为（代码层面）

- `CTaskBarDlg::SafeLayoutEnabled()`：配置 `taskbar_layout_engine`（默认 true）且 Win11 任务栏、非 Wine。关闭时 `ApplySafeLayout` 直接返回，走原 `CWin11TaskbarDlg::AdjustTaskbarWndPos` 逻辑。
- `CWin11TaskbarDlg` 探测：`TrayNotifyWnd`、`Start`、`MSTaskSwWClass`（深度≤4）、`Search`、`Widgets`，句柄缓存+TTL（`taskbar_probe_ttl_ms`，默认 5000）与最大过期（`taskbar_probe_max_stale_ms`，默认 30000）；失败保留旧值直到过期；从未成功过则回退原逻辑。
- 布局：`ComputeLayout` 输出窗口矩形、每个显示项矩形（更新 `m_item_rects`，热区/菜单使用实际布局）、多行（`taskbar_max_rows` 默认 2，上限 3；水平单行时固定 1）与压缩间距/折叠（`taskbar_compress_spacing`、`taskbar_min_items`）、显示滞回（`taskbar_show_stable_ticks`，默认 3）与隐藏即时、居中/靠左/靠 Start 吸附、`tbar_wnd_on_left`、`avoid_overlap_with_widgets`、`window_offset_*`。
- 空间不足：隐藏本程序任务栏窗口（`SW_HIDE`，不触碰 Shell 子窗/托盘/输入），保留托盘入口；资源恢复后显示。
- 嵌入校验：每 tick 核对 `GetParent(GetSafeHwnd())==m_hTaskbar`；未嵌入时 `DecideEmbedAction` + `RetryPolicy` 退避重试（`taskbar_retry_base_ms`/`taskbar_retry_max_ms`），连续失败或任务栏句柄失效则隐藏并交回宿主 10 秒重开机制。
- 自动隐藏/全屏：`m_rcTaskbar` 与显示器工作区交集高度 `< DPI(4)` 或宽 `< DPI(16)`、`SHQueryUserNotificationState` 返回独占全屏(3)/演示模式(4) 时隐藏；恢复可见后自动显示。
- `TaskbarCreated`（Explorer 重启）走宿主 `OnTaskBarCreated` 重开窗口，`InitTaskbarWnd` 复位探测缓存与布局状态。
- 入口点只在 `CWin11TaskbarDlg::AdjustTaskbarWndPos` 首行接管；`ApplySettings` 重置后重新评估；竖置任务栏暂保持原逻辑。

配置键（`CommonData.h` 的 `TaskbarData`，读写见 `TrafficMonitor.cpp` LoadConfig/SaveConfig）：`taskbar_layout_engine`、`taskbar_compress_spacing`、`taskbar_max_rows`、`taskbar_min_items`、`taskbar_show_stable_ticks`、`taskbar_probe_ttl_ms`、`taskbar_probe_max_stale_ms`、`taskbar_retry_base_ms`、`taskbar_retry_max_ms`。

## 4. 真机桌面验收步骤（待执行，本次未运行）

> 本次为纯编码/离线验证，未启动 GUI、未操作桌面。以下步骤由总管/验收人在桌面可用时执行；每步记录结果与截图路径。

1. **基本嵌入与位置**：用候选 exe 启动；确认任务栏窗口嵌入 `Shell_TrayWnd`、位于托盘左侧（默认靠右安全区），不遮挡通知区/时钟；切换“任务栏居中显示 + 靠左/靠 Start/靠右”设置，位置与旧版一致或更优。
2. **Start 隐藏**：隐藏开始按钮（或使用无 Start 按钮的布局/环境）时，窗口不与其重叠、不跑到屏幕外。
3. **多行/压缩/折叠/隐藏**：加宽/缩窄任务栏或增减显示项，观察：先压缩间距→折叠低优先级项→（或增行，`taskbar_max_rows`）→仍不足则窗口隐藏且托盘图标仍在；恢复后回显；连续拖动时不闪烁（显示 3 tick 滞回）。
4. **自动隐藏任务栏**：开启自动隐藏，窗口应隐藏；呼出任务栏时恢复；关闭自动隐藏后正常。
5. **全屏/演示**：进入独占全屏（游戏/视频）或演示模式时隐藏，退出后恢复。
6. **DPI/分辨率/多屏**：切换缩放、分辨率、主副屏。检查位置、尺寸、字号与负坐标副屏（左/上方的副屏）不越界、不遮挡。
7. **Explorer 重启**：任务管理器重启 `explorer.exe`，确认任务栏窗口自动恢复嵌入且无重复窗口、无残留黑色窗口。
8. **嵌入失败/恢复**：若观察到父窗失效（例如任务栏重启瞬间），窗口应隐藏而不是留在桌面左上角；10 秒内恢复；必要时查看日志。停止/重启应干净退出。
9. **回退开关**：将 `taskbar_layout_engine` 置 0（或旧配置），确认回到原 Win11 逻辑、位置与旧版一致。
10. **点击/菜单/提示**：在 1–3 步各布局状态下右键菜单、鼠标悬停提示、点击热区与显示位置一致。
11. **资源与稳定性**：观察 2 分钟 CPU/句柄无持续增长；切换自动隐藏/全屏/DPI 多次不崩溃。

## 5. 未验证项与已知风险

- 以上真机步骤均未执行；本机桌面/Explorer 操作由总管统一安排。
- “最近有效/过期/不可用三态显示”与“阈值颜色”在本分支未做 UI 绘制：布局引擎已按探测状态执行“最近有效几何继续使用 → 过期隐藏 → 不可用回退原逻辑”，但显示项数值的有效性/时间戳来自采集层（另一分支 helper），需由总管接线后在渲染层做三态/阈值着色。
- 宿主 `OpenTaskBarWnd` 在 Create 后无条件 `ShowWindow(SW_SHOW)`；若任务栏缺失，`OnInitDialog` 中的隐藏可能被撤销，窗口最多闪现约 100ms（下一拍 `ApplySafeLayout` 再隐藏）。可在宿主重开处按需改成 `ShowWindow(SW_SHOWNOACTIVATE)` 或延迟显示。
- 竖置任务栏（左右侧）未接入新布局，保持旧逻辑；`m_probe*` 句柄缓存失效时按深度限制重新查找，未使用 UIA，探测成本为固定枚举（无阻塞循环）。
- 自动化仅覆盖纯逻辑；嵌入/显示/恢复路径依赖真机与 Explorer 行为，未经实测。
