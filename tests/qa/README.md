# TaskBarPlusPlus 1.87.2 验证

在仓库根目录用 PowerShell 7、Python 3.12 和 psutil 运行。测试输入使用合成文本和独立便携配置。先完成主构建与打包，保留本次构建的 `artifacts/release-build.json` 和 `artifacts/plugin-validation`。同一时间只运行一个主程序测试。

```powershell
$base = "artifacts/qa-" + (Get-Date -Format "yyyyMMdd-HHmmss")
$name = 'TaskBarPlusPlus-1.87.2-x64'
python -B -X utf8 tests/qa/verify_release.py "dist/$name.zip" "$base/extracted"
$bin = "$base/extracted/$name"
pwsh -NoProfile -File tests/qa/Verify-PackageContract.ps1 -Output "$base/rejection"
pwsh -NoProfile -File tests/qa/Verify-Cli.ps1 -PromptExe "$bin/PromptLibrary.exe" -HelperExe "$bin/TrafficMonitorSensors.exe" -OutputDir "$base/cli" -BuildDir "$base/qa-build"
pwsh -NoProfile -File tests/qa/Test-ReleaseWindows.ps1 -Runtime $bin -Output "$base/native" -IncludePanels -Seconds 20 -Cycles 40 -Stress 20
pwsh -NoProfile -File tests/qa/Test-PromptAlias.ps1 -Runtime $bin -Output "$base/aliases"
pwsh -NoProfile -File tests/prompt/Test-FirstPaint.ps1 -Output "$base/paint"
```

测试套件使用独立的 Windows 桌面和真实程序窗口。它不会重启系统 Explorer、切换显示器、改变电源状态或向其他应用发送键盘输入。模拟任务栏用于测试消息分发、外壳短暂停顿、拒收首次托盘注册、可见指标需求和布局变化。系统任务栏单独测量。

日常宿主占用快捷键时，可将上面的 Test-ReleaseWindows 命令分成两个阶段。在使用中的主程序旁运行 `-Phase WhileHostRunning`，再在正常退出主程序后，用另一个空输出目录运行 `-Phase HotkeysOnly`。两个阶段均通过才算覆盖整套测试。快捷键测试会核实实际注册、释放以及 WM_HOTKEY 通知链路，不注入全局按键。

### 1.87.2 首帧和 GPU 回归

首帧探针链接同一构建的 Release 对象，在不可见桌面检查当前测试线程。它检查首个排队标记到达前是否已绘制父窗和子控件、背景像素是否符合主题、首次绘制处于应用遮蔽下以及随后是否解除了遮蔽。独立的 `native_first_frame.py` 直接启动发布包里的程序，在合成插入点旁观察 18 组窗口几何。热键阶段另测实际注册、注销和 WM_HOTKEY 分发。它们无法替代显示器实际扫描输出或真人按键试用。

GPU 硬件正例要求插电、关闭节能模式、单块在场的 PCI 显卡直连物理屏幕且系统报告 D0。先核实本机满足条件。第一条命令只在测试文件中替换 Windows 查询返回值，不打开任何设备。作为对照，合成助手的宿主集成测试需要交流供电，以便宿主允许启动助手。测试不改变供电状态。硬件脚本在预检不能确认时会报告跳过并返回非零状态。

```powershell
pwsh -NoProfile -File tests/sensors/Test-DisplayRoute.ps1 -Output "$base/synthetic-routes"
pwsh -NoProfile -File tests/sensors/Test-ActiveGpu.ps1 -BuildDir artifacts/build/tests
python -B -X utf8 tests/sensors/verify_gpu_permissions.py $bin
python -B -X utf8 tests/qa/native_gpu.py $bin "$base/gpu" --require-active
python -B -X utf8 tests/qa/native_gpu.py $bin "$base/skin" --skin
python -B -X utf8 tests/qa/native_gpu.py $bin "$base/failures" --fake artifacts/build/tests/fake_sensor_worker.exe
python -B -X utf8 tests/qa/native_gpu_menu.py $bin "$base/gpu-menu" --fake artifacts/build/tests/fake_sensor_worker.exe
pwsh -NoProfile -File tests/qa/Verify-Config.ps1 -ConfigFile "$base/gpu/test-config.ini" -OutputDir "$base/config-gpu"
```

### 性能与显示

以下命令需要在含有两个原始提交的完整 Git 仓库里运行。对照程序按提交原样导出，互不覆盖。三个版本使用同一个独立 Win32 测试桌面、模拟任务栏和基线配置。脚本要求交流供电和已处于 D0 的 NVIDIA 输出，避免在独显休眠时运行不会按需裁剪 GPU 计数器的旧版。

```powershell
pwsh -NoProfile -File tests/qa/Build-PristineReferences.ps1 -Output "$base/references"
python -B -X utf8 tests/qa/compare_native_profiles.py --references "$base/references" --runtime $bin --output "$base/compare" --warmup 30 --seconds 120 --rounds 3
python -B -X utf8 tests/qa/compare_native_profiles.py --references "$base/references" --runtime $bin --output "$base/compare-gpu" --warmup 30 --seconds 120 --rounds 3 --gpu
```

针对已明确指定的实际安装目录，`live_soak.py` 只观察目标进程组、资源、任务栏几何和焦点计数。它不读取提示词、按键或剪贴板。使用 `live_power.py` 可获得 Windows 活动显示路径的厂商及 PnP 报告的最近电源状态，不能判定 D3cold 或实际功耗。

```powershell
python -B -X utf8 tests/qa/live_soak.py $runningFolder "$base/live" --seconds 1800 --interval 2
python -B -X utf8 tests/qa/live_visibility.py $runningFolder --seconds 1200
python -B -X utf8 tests/qa/live_power.py --runtime $runningFolder --samples 19 --interval 5 --output "$base/power.csv"
```

交互测试应约定测试时段。以下脚本会打开窗口或临时改变系统状态，不包含在默认测试中。仅在获得当前桌面使用者明确授权后执行。不要在文件传输、工作会议或用户正在编辑时运行。

- `live_taskbar_modes.py $runningFolder auto` 会临时启用自动隐藏，必要时在空闲后移出停在任务栏上的指针，检查收起、恢复和命中，随后恢复原开关。若用户改变了指针位置则保留新位置。
- `live_taskbar_modes.py $runningFolder fullscreen` 打开 4 秒的本地全屏窗口，可按 Esc 退出。前台被系统拒绝时测试会失败，不会强抢焦点。
- `live_controls.py $runningFolder --include-picker` 会向本程序投递窗口消息，检查真实菜单、设置和搜索视图。不发送全局输入，也不能替代实体按键试用。
- `native_transfer.py $bin/PromptLibrary.exe "$base/live-edit" --session` 仅使用两个受控测试窗口和临时数据库。只在确认前台和目标身份时才向标准 Edit 替换选区。
- `guided_foreground.py` 是可选的人工发起检查。只在操作人明确同意弹出说明窗口后使用。必须由操作人单击开始，才会进入短暂全屏、切换并还原自动隐藏、打开独立测试库和执行原生 Edit 选区替换。没有进入本轮无人值守验收范围。

新版本 `--gpu` 使用同一份五指标配置，合计所有进程并核对助手授权列表。每一轮中途改变进程组会使测试失败。实机采样的 `group_cpu_machine_percent` 为进程组累计 CPU 时间除以墙钟时间和逻辑处理器数。若 `process_group_changes` 非零，短暂进程可能只计到部分用量。工作集直接相加会重复计算共享页，私有内存另外列出。

上一版本记录仍可以用旧版汇总脚本复算。

```powershell
python -B -X utf8 tests/qa/summarize_live.py evidence/review-1.87.1/data "$base/recomputed.json"
python -B -X utf8 tests/qa/summarize_live.py evidence/review-1.87.2/data "$base/recomputed-1.87.2.json"
```

### 严格的任务栏点位检查

```powershell
python -B -X utf8 tests/qa/taskbar_environment.py
pwsh -NoProfile -File tests/qa/Test-NativeTaskbar.ps1 -Runtime $bin -Output "$base/default" -Profile DefaultMetrics -Seconds 20
pwsh -NoProfile -File tests/qa/Verify-Config.ps1 -ConfigFile "$base/default/run/config.ini" -OutputDir "$base/config"
foreach ($round in 1..3) {
    pwsh -NoProfile -File tests/qa/Test-NativeTaskbar.ps1 -Runtime $bin -Output "$base/baseline-$round" -Profile Baseline -Warmup 30 -Seconds 120
    if ($LASTEXITCODE) { throw "Round $round failed" }
}
```

运行系统任务栏脚本时需保持桌面解锁且可见。脚本只操作自己启动的便携副本。默认同时要求桌面命中测试和控件消息响应均为 27/27。如果桌面被覆盖，`-MeasureGeometry` 可以单独统计几何、直接响应与资源，不能将这种模式作为桌面指针验收。测试背景和结果见[本版记录](../../evidence/review-1.87.2/验收记录.md)。

## 1.86.4 历史脚本与证据

本目录包含两类验证：§3–§6 为**非桌面**验证（命令行、测试套件、静态配置审计、资源采样）；§8 为 2026-12-23 下午补充的**桌面补充测试**脚本（真实键盘/鼠标悬停、提示词异常、模块长时驻留、helper 崩溃重启），运行时会短暂启动被测 GUI 并经真实输入/窗口消息驱动；其余 GUI 验收（右键菜单、Explorer 重启、主题截图等）仍由 lead 执行并留证。

## 1. 前置条件

- Windows 10/11 x64，PowerShell 7（`pwsh`）。
- Visual Studio 2022 Build Tools：MSVC v143 x64 工具集 + Windows SDK（含 `winsqlite3.lib`）。
  构建宿主 `TrafficMonitor_Lite.sln` 还需 ATL/MFC（`scripts/build-release.ps1` 会查找本机已安装的 atlmfc，或接受 `-AtlmfcRoot`）。
- 无 Python / Node 依赖；脚本不写注册表、不写用户环境，所有产物落在 `artifacts/` 或 `-OutputDir` 指定目录。

## 2. 构建（从仓库根运行）

```powershell
# 一键构建宿主 Release (lite) + 传感器辅助进程 + 提示词库，并运行全部非桌面测试
pwsh -NoProfile -File scripts/build-release.ps1 -RunTests

# 单独构建
pwsh -NoProfile -File PromptLibrary/build.ps1 -Configuration Release -OutputDir artifacts/build/qa/cli
pwsh -NoProfile -File TrafficMonitor/Sensors/build_helper.ps1 -Configuration Release -Platform x64
```

构建产物固定位置：`Bin/x64/Release (lite)/TrafficMonitor.exe`、`Bin/x64/Release/TrafficMonitorSensors.exe`、
`Bin/x64/Release/PromptLibrary.exe`（`build-release.ps1` 会把后两者复制到 `Release (lite)` 运行目录）。

## 3. Verify-Cli.ps1 — 命令行与测试套件

```powershell
pwsh -NoProfile -File tests/qa/Verify-Cli.ps1 -OutputDir evidence/qa/cli-run
# 指定已有 exe、指定构建目录、跳过部分套件、为上游抖动套件允许重试：
pwsh -NoProfile -File tests/qa/Verify-Cli.ps1 -PromptExe Bin/x64/Release/PromptLibrary.exe -BuildDir artifacts/build/qa/cli -OutputDir artifacts/qa-runs/cli -SensorRetry 2
pwsh -NoProfile -File tests/qa/Verify-Cli.ps1 -SkipPromptTests -SkipSensorTests
```

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `-Root` | 脚本上两级（仓库根） | 工作树根目录 |
| `-PromptExe` | 空（自动构建） | 复用已有 `PromptLibrary.exe`；文件不存在会立即失败退出 |
| `-BuildDir` | `<Root>/artifacts/build/qa/cli` | 自动构建输出目录；若目录中已有 `PromptLibrary.exe` 则直接复用 |
| `-OutputDir` | `<Root>/artifacts/qa-runs/cli` | `report.md`、`results.json`、`stdout/` 日志位置 |
| `-SkipPromptTests` / `-SkipSensorTests` | 关 | 跳过对应套件 |
| `-SkipSensorHelperSmoke` | 关 | 给 `tests/sensors/run_tests.ps1` 传 `-SkipHelper`；不传时若辅助 exe 不存在，套件会自行打印 `helper smoke skipped` 并标记 `helperSmoke=skipped-no-helper-exe` |
| `-SensorRetry` | `0` | 传感器套件失败后的额外重试次数。重试通过的行在报告中标为“通过(重试后/抖动)”、`Flaky=true`，不会伪装成首次通过 |
| `-TimeoutSec` | `180` | 每个子进程超时 |

覆盖内容：`PromptLibrary --selftest`（43 项）、`--help`、未知参数（退出码 2）、导入缺失文件/坏 JSON/末尾多余内容/缺失数据库/损坏备份（退出码 1）、合法导入导出、冲突策略 `skip`/`duplicate`、SQLite 备份与恢复（含回滚文件、恢复后导出内容核对）、缺失 exe 启动失败路径、`tests/prompt/run_tests.ps1`（401 项）、`tests/sensors/run_tests.ps1`（json/client/pdh_lazy + 可选 helper smoke）。
所有提示词命令都显式传 `--db <OutputDir>/temp/*.sqlite3`，不触碰真实用户库。

输出：`RESULT passed=N failed=N flaky=N report=...`，`failed>0` 时退出码 1，否则 0；退出码 0 也可能包含 `flaky>0`，需读报告。

## 4. Verify-Config.ps1 — 自动更新与模块配置静态审计

```powershell
pwsh -NoProfile -File tests/qa/Verify-Config.ps1 -OutputDir evidence/qa/config-run
pwsh -NoProfile -File tests/qa/Verify-Config.ps1 -ConfigFile artifacts/baseline-runs/smoke-modules/config.ini -OutputDir artifacts/qa-runs/config
```

纯源码/文本检查，不启动 GUI、不写用户 `%APPDATA%`：
自动更新被禁用（`LoadConfig` 强制 `check_update_when_start=false`、`SaveConfig` 恒写 false、`CheckUpdate`/`CheckUpdateInThread` 只剩策略提示不触网/不开线程）；
`[modules]` 四个键（`monitor_enabled=true`、`prompt_library_enabled=false`、`advanced_sensors_enabled=false`、`prompt_library_hotkey=Ctrl+Alt+P`）在 Load/Save/CommonData 读写与默认值一致；
自动更新残留检查：`CommonData.h` 默认值应为 `false`，设置对话框应把 `IDC_CHECK_UPDATE_CHECK` 强制 `false` 并 `ShowWindow(SW_HIDE)`，满足时报 PASS（否则 WARN）。
`-ConfigFile` 省略时会顺带查找 `baseline-runs/smoke-modules/config.ini` 检查实际落盘键；不存在则该项 `WAIT/SKIP`。
退出码：有 FAIL 为 1，否则 0（WARN/SKIP 不失败）；结果在 `report.md`、`results.json`。

## 5. 基线与性能采样工具（阶段 0 已用）

| 脚本 | 用途 |
| --- | --- |
| `New-BaselineRunDir.ps1 -SourceExe <exe> -RunDir <dir>` | 创建隔离运行目录：exe 副本、`config.ini`（默认 `tests/qa/baseline-config.ini`）、`global_cfg.ini` 便携配置 |
| `Run-BaselineComparison.ps1` | 官方 Lite、基座 Lite 与候选交错运行（默认 3 轮、预热 30 s、采样 120 s），产物在 `artifacts/baseline-runs/formal-*` |
| `Run-CandidateComparison.ps1 -OutRoot <dir> -CandidateExe <exe> -ConfigFile <ini>` | 官方 Lite / 基座 Lite / 候选版三方交错（3 轮顺序 official→candidate→base / base→candidate→official），候选默认根 `Bin\x64\Release (lite)\TrafficMonitor.exe`，产物在 `artifacts/baseline-runs/candidate-*` |
| `Summarize-Baseline.ps1 -RunRoot <dir> -OutMd <md>` | 由原始采样生成 `baseline-report.md`；manifest 含 `candidate` 时自动出三版本对比列（旧两版本数据仍兼容） |
| `Measure-Process.ps1 -OutCsv <csv>` | 按进程记录 CPU 时间增量、私有字节、工作集、句柄、线程、GDI/USER、I/O |
| `Get-TaskbarSnapshot.ps1 -OutJson <json>` | 任务栏窗口几何/父子关系/UIA 快照 |

采样证据：`evidence/baseline/baseline-report.md`、`evidence/baseline/execution-receipt-1.md`（根目录 `evidence/baseline/` 有同一份副本）。
正式对比数据在仓库外 `artifacts/baseline-runs/formal-20261222/`（不入库，按需保留）。

## 6. 已知限制与复现注意

- **PDH 首样本抖动（已修）**：`tests/sensors/pdh_lazy_test` 在 `PdhQuery` 按需重开路径上偶发失败（完整套件中仍可出现，`GetFormattedCounterValue`/`PdhCollectQueryData` 返回瞬态状态导致）；`e477731` 最终修复为 `QueryValue`/`QueryValues` 各 8 次×100ms 重试，统一 `IsTransientPdhStatus` 覆盖 `PDH_CSTATUS_INVALID_DATA`、`PDH_INVALID_DATA`、`PDH_CALC_NEGATIVE_DENOMINATOR`、`PDH_CALC_NEGATIVE_VALUE`、`PDH_NO_DATA`，collect 失败也重试，成功接受 `ERROR_SUCCESS`/`PDH_CSTATUS_NEW_DATA`。复验：`artifacts/qa-runs/final-cli2/report.md` 22/22 全部通过，CPU 负载下 `pdh_lazy_test.exe` 15/15 通过；历史失败现场仍保留在 `evidence/qa/known-flake-pdh-run/`，`-SensorRetry 2` 仅作诊断用保留。
- 传感器 helper 冒烟：未在 `-BuildDir` 放 `TrafficMonitorSensors.exe`（或未传 `-HelperExe` 给 `run_tests.ps1`）时只会得到 `helper smoke skipped`，属预期；要做实机 helper 冒烟，把它放到套件查找的位置或用 `tests/sensors/run_tests.ps1 -HelperExe <path>`。
- §3–§6 这些脚本**不验证**真实鼠标/键盘输入、窗口绘制、DWM 主题、Explorer 重启、睡眠唤醒与独显行为；真实输入/驻留补充见 §8，仍未验证项见 `Acceptance-Matrix.md`。
- 脚本运行会写 `OutputDir` 与 `BuildDir`；`Verify-Cli.ps1` 的 `--selftest` 使用自身隔离临时目录。`Verify-Config.ps1` 只读，不修改任何 INI。

## 7. 本次已提交证据索引

- `evidence/qa/cli-run/`：最新 `Verify-Cli.ps1 -OutputDir evidence/qa/cli-run -SensorRetry 2` 结果（23 通过 / 0 失败 / 0 重试，exit 0）+ 每条命令的 stdout/stderr 与合成测试库。
- `evidence/qa/config-run/`：`Verify-Config.ps1 -OutputDir evidence/qa/config-run` 结果（PASS 6 / WARN 3 / FAIL 0，exit 0）。
- `evidence/qa/known-flake-pdh-run/`：重试功能加入前一次传感器套件失败的原始报告、日志与 `pdh_lazy_test.out.txt`。
- `evidence/qa/smoke-lead/`：lead 在 2026-12-23 00:45–00:47 对合并候选做的 prompt 热键冒烟与高级传感器启停冒烟日志副本（`lead-smoke-prompt.log`、`lead-smoke-sensors.log`、`lead-smoke-modules.ps1`），原文件在根 `artifacts/`。
- `tests/qa/Acceptance-Matrix.md`、`tests/qa/QA-Review.md`：验收矩阵与代码审查结论。
- `evidence/qa/supplemental-20261223/`：§8 补充测试报告与结果（键盘 18/18、提示词异常 17/17、helper 崩溃重启 5/5、30 分钟 soak、插件兼容与截图、最终 `Verify-Cli` 23/23 的副本）。

## 8. 桌面补充测试（2026-12-23 下午）

| 脚本 | 用途与关键点 |
| --- | --- |
| `Test-PromptKeyboard.ps1` | 隔离 `--db` + 合成数据，真实 `keybd_event`/`SendInput` 验证 Ctrl+F 聚焦过滤、Ctrl+N 新建、Tab 经标题/分类/标签/收藏/标签页/编辑框→保存/删除/复制按钮、Unicode 多行正文与 `{name}` 字面量、Ctrl+S 保存、`--export` 核对、列表选中后删除按钮可聚焦；18/18 通过 |
| `Test-PromptAbnormal.ps1` | 进程强杀/二次打开/导出、SQLite 备份恢复（含回滚文件）、独占锁失败不损坏、损坏库失败且文件不变、不可用路径失败、无残留；17/17 通过 |
| `Test-HelperCrash.ps1` | 隔离便携目录；强杀 `TrafficMonitorSensors.exe` 后宿主约 1.1s 自动拉起新 helper（新 PID、父进程=宿主）、`WM_CLOSE` 后无残留；5/5 通过（需 `TrafficMonitor.cpp` 中不因 `!IsRunning()` 提前返回的修复） |
| `Run-SoakTest.ps1` / `Analyze-Soak.ps1` | 30 分钟单项 soak：任务栏窗口/主窗隐藏、周期切换 sensors 开关、prompt 启停并各拉起两次（验证单实例与禁用关闭）、monitor 关闭再开、整段宿主采样与 30 秒快照；分析进程生命周期、关闭动作、窗口几何稳定、CPU/WS/私有字节/句柄趋势。`Run-SoakTest.ps1` 的 prompt 关闭查找用 C# `FindPromptWindow()`（避免 `$null`→空串）；`Analyze-Soak.ps1 -OutDir artifacts/soak-final` 输出报告。实跑结果 13/13 必需项通过（信息项 1 项为旧版脚本 3 次显式 WM_CLOSE 未定位到标题窗口，非宿主关闭路径失败）；分析器兼容旧日志 `leftovers=` 为空并改由新版脚本写入残留数，报告见 `evidence/qa/supplemental-20261223/soak/soak-report.md` |
| `Invoke-TaskbarHover.ps1` | 真实光标在任务栏窗口矩形内匀速往返悬停的驱动器，配合 `Run-CandidateComparison.ps1 -InteractiveHover` 做交互悬停负载采样（未执行） |
| `Get-TaskbarSnapshot.ps1` / `Measure-Process.ps1` | 追加：UIA 控件、DWM/样式、物理像素矩形；进程的 CPU 时间增量、私有/工作集、句柄/线程/GDI/USER、I/O |

说明：
- 运行补充脚本前确认没有其它 GUI 测试在操作桌面；键盘测试会设置前台窗口并在结束按 `WM_CLOSE` 关闭。
- 插件兼容实测：把 `Bin\x64\Release\plugins\PluginDemo.dll` 放进隔离目录 `plugins\`，`[task_bar]` 中 `tbar_display_item = 0`、`plugin_display_item = uQI0sH6a,B3tkxi5d`，任务栏窗口显示“日期2026/12/23 时间19:09”，几何 2,1557,214x26、可见、父窗 `Shell_TrayWnd`、owner=主窗口；截图与快照在 `evidence/qa/supplemental-20261223/plugin/`。
- 依旧未实测：多屏/混合 DPI、自动隐藏、真实全屏、S0 睡眠唤醒、电池供电独显休眠、运行中切换高对比度/深浅色、96 DPI、非中文语言、TranslucentTB+Wallpaper Engine 透明层级专项（基线时段 wallpaper32/wallpaperservice32、TranslucentTB 在运行但未做专项截图比对）、Markdown 预览/快速捕获真实选区的人工截图验收、交互悬停资源对比（脚本已备）。`Acceptance-Matrix.md`/`QA-Review.md` 已追加补充结论。
