# QA 代码审查与风险（候选 `fbc7107`）

> **Lead 补充（2026-12-23 02:46，最终修复 `e477731`）**
> - `pdh_lazy_test` 在完整套件中仍偶发失败：根因是 `PdhCollectQueryData` 瞬态失败或 `PdhGetFormattedCounterValue` 返回未列入重试的瞬态状态（如 `PDH_CALC_NEGATIVE_DENOMINATOR`/`PDH_CALC_NEGATIVE_VALUE`/`PDH_NO_DATA`）。`TrafficMonitor/PdhHardwareQuery/PdhQuery.cpp` 的 QueryValue/QueryValues 改为 8 次×100ms 重试并统一 `IsTransientPdhStatus`，collect 失败也纳入重试；接受 `ERROR_SUCCESS`/`PDH_CSTATUS_NEW_DATA`。
> - 复验：`tests\sensors\run_tests.ps1` 全部通过（PDH 测试 + helper smoke），3 个 CPU 忙任务下 `pdh_lazy_test.exe` 连续 15/15 通过；`tests\qa\Verify-Cli.ps1` 22/22 通过（`artifacts\qa-runs\final-cli2\report.md`）；重建后宿主 SHA256 `2C3618CE05CC199A3048C880B941E4EFBEE2662F25C54C4448FDBF6333B23F9A`（2,182,144B）。
> - 最终三方资源对比已用该哈希重跑，结果见 `evidence/lead/candidate-comparison-final.md`。

> **Lead 复核（2026-12-23 02:12，最终候选 `f8e24ec`）**
> - 审查后已修复并合入：① PDH 懒重开重试与接受 `PDH_CSTATUS_NEW_DATA`（`648bc9d`/`54dcfa3`，`TrafficMonitor/PdhHardwareQuery/PdhQuery.cpp:77,106`，QueryValue/QueryValues 各重试 4 次×100ms）；② 自动更新残留（`CommonData.h:364` 默认 `false`；`GeneralSettingsDlg.cpp:276-278` 初始化强制 `false` 并隐藏复选框；`485/492` 保存仍强制 `false`）；③ `build-release.ps1` 复制前创建目录；④ 任务栏嵌入校验改用 `GetAncestor(GA_PARENT)`（`f8e24ec`）。
> - 仍未处理（低优先，已记录限制）：未加 `/Brepro`（同源码构建哈希不保证一致，发布以唯一 canonical 构建的三个 exe 哈希为准）；`ApplyAdvancedSensorsEnabled` 死代码保留；helper/宿主强杀实测、插件 ABI、睡眠电源、多屏 DPI、30 分钟长时、浅色/高对比度主题未验证。
> - 本文件下方的“未验证”判断是 01:15 的 QA 时点；lead 后续已验证的 GUI/热键/提示词读写/Explorer 重启见 `evidence/lead/final-gui-acceptance.md` 与 `tests/qa/Acceptance-Matrix.md` §7.4。


- 审查范围：`feat/qa-verification` 合并 master `477d66c` 后的工作树 `artifacts/wt/e-qa`；即 B（采集/模块/宿主接线）、C（提示词库）、D（Fluent 主题）、auto-update 禁用、热键修复、构建/打包脚本。A（任务栏）尚未合并，不在本轮。
- 审查方式：`git log/diff` 静态走查 + 关键词扫描（TODO/FIXME、不安全字符串/进程 API、生命周期/句柄）+ 直接读关键函数；对无法离线证明的项只列“未验证”，不推断通过。
- 已执行验证（非桌面）：`tests/qa/Verify-Cli.ps1`（通过 23 / 失败 0 / 重试 0，exit 0）、`tests/qa/Verify-Config.ps1`（PASS 6 / WARN 3 / FAIL 0，exit 0）；证据在 `evidence/qa/cli-run/`、`evidence/qa/config-run/`。

## 1. 结论

- 未发现会立即阻断命令行/单元测试/默认启动路径的致命缺陷；默认配置下：监控开启、提示词库与高级传感器关闭，自动更新路径为只读提示。
- **1 个应处理的间歇缺陷**：按需初始化 PDH 容器在关闭后立即重开时，rate 类型计数器偶发拿不到有效样本，导致 `pdh_lazy_test` 间歇失败（也意味着产品里该路径并非稳定成功）。这是真实产品路径缺陷，不只是测试问题。
- **1 个 UI 误导残留**：自动更新被禁用后，设置对话框仍显示并会保存“启动时检查更新”复选框，`CommonData.h` 默认值仍为 true（虽被 Load/Save 覆盖）。
- 热键修复与模块启停有 lead 冒烟日志支撑（工作正常），但冒烟所用 exe 与本轮 QA 重建件哈希不同（非可复现构建），最终候选需要按同一制品重跑。
- 构建/打包脚本可运行（`lead-build-release.log` 成功，含测试）；`package-release.ps1` 尚未实跑，便携包未生成。
- Fluent UI、提示词 GUI、任务栏、睡眠/独显、主题/高对比度、多屏 DPI 等没有桌面证据，全部标“未验证”。

## 2. 发现与建议

| 级别 | 位置 | 问题 | 证据 / 影响 | 建议 |
| --- | --- | --- | --- | --- |
| 中（真实缺陷） | `TrafficMonitor/PdhHardwareQuery/PdhQuery.cpp:27-61,69-86`（另 `QueryValues:88-126`） | `Release()` 重置 `isInitialized`；`Initialize()` 只做一次 `PdhCollectQueryData`；`QueryValue()` 紧接着再 collect 并 `PdhGetFormattedCounterValue`，若两次采样间隔过短返回无效数据就直接 `return false`，无重试/首样本处理。测试 `tests/sensors/pdh_lazy_test.cpp:43,75` 在 Close/重开后立即可见 | 同一套件在不同时刻 fail/pass（见 `evidence/qa/known-flake-pdh-run/`：`pdh_lazy_test` 于 `:43` 失败；5 分钟前同二进制在早期一次运行通过；从仓库根直跑 10 次通过）。真实影响：`CPdhQuery` 被按需关闭/重开时（例如采集恢复、可见项重新订阅）首轮读数可能失败/显示不可用 | 二选一并写测试：① `QueryValue/QueryValues` 对“刚重开”的查询在格式化失败（`PDH_INVALID_DATA`/`PDH_CSTATUS_INVALID_DATA`）时短间隔重采一次（注意 100 ms 上限、避免 UI 线程长阻塞；最好放到采集线程）；② 或在 `Release` 后保留一次“预热采样”并在之后固定间隔再采。修后连跑 `pdh_lazy_test` ≥50 次验证；如不修，须由 lead 明确接受并在验收报告记“失败/已知缺陷” |
| 中（UI 误导，非功能） | `TrafficMonitor/CommonData.h:353`；`TrafficMonitor/GeneralSettingsDlg.cpp:275,485,492` | 自动更新禁用后：结构体默认仍 `true`；设置对话框仍显示复选框，确定时把 `m_general_data.check_update_when_start` 设为勾选值并立即调 `CheckUpdateInThread(true)`（只弹策略提示） | `Verify-Config` 2 条 WARN 为证；`evidence/qa/smoke-lead/lead-smoke-modules.ps1` 相关项未测此 UI；运行时 `LoadConfig:157`、`SaveConfig:393` 强制 false、`CheckUpdate:857`/`CheckUpdateInThread:933` 不触网，故无实际更新风险；但用户会看到并误以为可开启检查更新。旧 `baseline-runs/smoke-modules/config.ini` 中 `check_update_when_start=true` 是 5ff765f 之前旧 exe 留下的 | 把 CommonData 默认改 `false`；在对话框隐藏或禁用该复选框；`Verify-Config` 的 WARN 会随之转 PASS |
| 低（可维护性） | `TrafficMonitor/TrafficMonitor.cpp:652-664` | `CTrafficMonitorApp::ApplyAdvancedSensorsEnabled()` 定义/声明后没有任何调用方；启用逻辑在 `TrafficMonitorDlg.cpp:1261-1268`（启动）与 `3014-3027`（菜单）各写了一份 | `git grep ApplyAdvancedSensorsEnabled` 仅命中定义与头文件；当前行为正确但两份逻辑易漂移 | 让对话框两处改调该函数，或删除死代码 |
| 低（可复现构建） | `PromptLibrary/build.ps1`；`scripts/build-release.ps1` | 同一源码两次构建 SHA 不同：lead 00:55 构建 `PromptLibrary.exe` SHA256 `1F7CFAB2…4C1`；QA 01:09 重建为 `94B0C5A0…1F1D`（`evidence/qa/cli-run/results.json` 有记录）。未见 `/Brepro`、`/DEBUG:NONE`、固定 `SOURCE_DATE_EPOCH` | 计划要求“从指定 SHA 重建并记录精确 exe 哈希”；当前无法由第三方复现同一哈希，只能复现行为。QA 的 CLI 结论只对应 QA 重建件的哈希 | 在发布脚本对 MSVC 加 `/Brepro` 并记录每个 exe 的 SHA256 到证据；最终候选冻结后只发布一次 canonical 构建的哈希；验收以该哈希重跑 `Verify-Cli -PromptExe` |
| 低（脚本健壮性） | `scripts/build-release.ps1:116-130` | 若 `-SkipHost` 且 `Release (lite)` 目录不存在，后续 `Copy-Item` 到 `$runtimeDir` 会失败；另外构建脚本先起 host 再看 helper，若 host 编译成功但 helper 缺失，会留下半成品目录 | 静态路径检查，非已发生故障 | 在复制前 `New-Item -ItemType Directory -Force -Path $runtimeDir`；失败时清理或明确报错 |
| 低（部署依赖） | `PromptLibrary/build.ps1` 链接 `winsqlite3.lib`；`PromptStore.cpp:99` 默认库 `%APPDATA%\\TaskBarPlusPlus\\prompts.sqlite3` | 依赖系统自带的 `winsqlite3.dll`（本机 System32 存在；Win10 1709+/Win11 一般自带），便携包不携带 | 属于计划 C.2 要求评估的“系统 winsqlite3 vs 固定版本”；干净机器若缺该 DLL，`PromptLibrary.exe` 将无法启动/加载失败，CLI 与自检也会受影响 | 在干净便携目录验收时确认目标系统版本；若不满足，改用静态 SQLite 或随包提供 DLL 并写许可证 |
| 低（空闲进程） | `TrafficMonitor/Sensors/SensorWorkerClient.cpp:413-417,445,680-701` | helper 通过匿名管道 + `CreateProcessW` 启动，命令行正确引用；未见 Job Object；父进程被强杀时依赖 `--parent-pid`/空闲超时（宿主设 60 s）回收 | 非正常退出路径未实测；**未验证**真实强杀宿主后的 helper 残留时长 | lead 验收时强杀宿主并计时观察 `TrafficMonitorSensors.exe` 是否 ≤数秒退出（或确认 helper 的 `--parent-pid` 检查周期） |

静态扫描未见 `TODO/FIXME/XXX`、`strcpy/wcscpy/sprintf` 等不安全用法；`swprintf_s` 均在固定缓冲区并受格式约束；`Json.cpp`/`PromptStore.cpp` 使用参数化 SQL 与自定义 JSON 解析（用户输入仅作数据），未发现明显缓冲区溢出或注入路径。`PromptLibrary --selftest`（43）与 `PromptStoreTests`（401）在本轮通过。

## 3. 各模块审查意见

- **B 采集/模块**：`PdhQuery` 的按需初始化方向正确（构造函数不再立即开 PDH），但上述首样本时序缺陷需处理；`TrafficMonitorSensors.exe` 独立工程只链接 PDH/powrprof/Win32，不加载 NVML/D3D/LHM，符合默认不触碰独显的原则（真机仍需按矩阵验证）；宿主 `StartAdvancedSensors`/`PollAdvancedSensors` 为非阻塞异步模型（`Request` 只写管道，`Poll` 出队），默认关闭并在失败时回滚开关、通知用户，合理；helper 缺失时只提示不崩溃（冒烟有 `missingExe` 项但该日志来自 prompt 冒烟，见 §4）。
- **C 提示词库**：CLI 正常/失败路径完整（缺文件、坏 JSON、尾随内容、缺库、坏备份、未知参数、缺失 exe 均有确定退出码与可读错误）；导入/导出/备份/恢复往返与恢复后内容核对通过；冲突策略 `skip`/`duplicate` 通过；热键绑定修复（`cac79e5`）有 lead 冒烟：启用后热键可拉起面板、禁用后热键与面板均消失、重启用恢复、退出无残留、缺失 exe 不拉面板。GUI 全流程、自动保存、快速保存（UIA/剪贴板）、强杀恢复、旧库迁移均未验证。
- **D Fluent UI**：`FluentTheme` 用动态加载 `DwmSetWindowAttribute`、高对比度回退、字体缓存，静态结构无明显泄漏点；但没有任何真实截图/高对比度/多屏 DPI/系统主题切换证据，无法给出质量结论（见矩阵）。
- **auto-update**：`LoadConfig`/`SaveConfig` 恒 false，`CheckUpdate` 仅策略提示、`CheckUpdateInThread` 不开线程不触网（`Verify-Config` 4 条 PASS）；残留两处见上表。
- **构建/打包**：`scripts/build-release.ps1 -RunTests` 有 lead 全流程成功日志（宿主/helper/PromptLibrary 构建 + selftest 43/0 + prompt 401/0 + sensor 全过，`evidence/qa/smoke-lead/lead-build-release.log`）；`scripts/package-release.ps1` 存在但未执行，便携包与 `dist/` 未产出，干净目录启动未验证。

## 4. 证据时点与“已通过”的边界

- **本轮 QA 亲自运行并落盘**：`Verify-Cli.ps1`（exit 0，23/0/0，PromptLibrary SHA `94B0C5A0…1F1D`）、`Verify-Config.ps1`（exit 0，6/3/0）。
- **lead 冒烟副本（`evidence/qa/smoke-lead/`）**：`lead-smoke-prompt.log`、`lead-smoke-sensors.log`、`lead-smoke-modules.ps1`、`lead-build-release.log`，产生于 2026-12-23 00:45–00:55，对应当时候选构建（`TrafficMonitor.exe` SHA `676C0E45…3157`、`PromptLibrary.exe` SHA `1F7CFAB2…4C1`），**不等于**当前 `fbc7107` 或最终集成 A 后的候选；最终候选须重跑。
- **本次未运行、留待 lead**：任何 GUI/桌面截图、`TrafficMonitor.exe` 启动、`PromptLibrary.exe` GUI、真实 `TrafficMonitorSensors.exe` 冒烟（QA 的传感器套件因构建目录未放 helper 而标记 `helperSmoke=skipped-no-helper-exe`；lead 的 `lead-build-release.log` 曾跑过 `helper --list/--once/serve` 并通过）、真实输入/任务栏几何/Explorer 重启/睡眠电源/主题/资源三轮与 30 分钟长时。

## 5. 未验证项清单（汇总）

1. 任务栏输入、几何/恢复/Explorer 重启、混合 DPI、自动隐藏（全部未验证）。
2. S0 睡眠唤醒、AC/DC、独显是否被探测或初始化、真实温度/功耗读取与不可用标记（未验证；仅静态确认安全路径无独显库）。
3. 提示词 GUI 全流程、自动保存/强杀恢复/旧库迁移、快速保存权限与前台目标窗口、默认 `%APPDATA%` 数据库读写（未验证）。
4. 真实 helper 崩溃/超时后宿主存活与自动重启回收、宿主强杀后 helper 残留时长、插件 ABI/既有插件回归（未验证）。
5. 最终候选的三方资源对比、提示词/高级采集单列资源、30 分钟长时（未验证；基线已完成）。
6. 便携包生成与干净目录启动、Fluent 深浅色/高对比度/强调色/多屏 DPI/TranslucentTB 与 Wallpaper Engine 共存（未验证）。

## 6. 给 lead 的最小后续动作清单

1. 合并 A 任务栏后冻结候选 SHA；决定 PDH 首样本缺陷是现在修（建议）还是记录为已知缺陷；顺手改 `CommonData` 默认值、隐藏设置复选框（各 1 行级改动，改后 `Verify-Config` 即转 PASS）。
2. 用最终候选重建并记录 host/helper/PromptLibrary 三个 exe 的 SHA256；第三方复现要求高时先加 `/Brepro`。
3. 跑 `pwsh -NoProfile -File tests/qa/Verify-Cli.ps1 -PromptExe <最终 PromptLibrary.exe> -OutputDir evidence/qa/cli-final` 与 `Verify-Config.ps1 -ConfigFile <新生成的 config.ini> -OutputDir evidence/qa/config-final`；若仍偶发 PDH 抖动，加 `-SensorRetry 2` 并保留 FLAKY 标注。
4. 执行 `scripts/package-release.ps1` 做便携包与干净目录烟测；按 `tests/qa/Acceptance-Matrix.md` 逐项 1–7 完成桌面验收并补证（尤其 Survivor: Explorer 重启、强杀 helper/宿主、睡眠唤醒、主题截图、资源三轮）。

## 7. Lead 补充收尾结论（2026-12-23 19:22）

- 已补齐并复核：提示词 GUI 纯键盘全流程 18/18（修复编辑框/预览 Tab 焦点被困与保存后删除按钮未刷新；`PromptLibrary/Gui.cpp`）；提示词异常结束/锁/损坏库/备份恢复 17/17；helper 强杀自动重启 5/5（修复 `PollAdvancedSensors` 的 `!IsRunning()` 早退；`TrafficMonitor.cpp`）；30 分钟 soak 必需项 13/13（`Analyze-Soak.ps1` 修正旧日志 `leftovers=` 空值解析，`Run-SoakTest.ps1` 末端事件改填残留数/samplesRows；信息项 1 项为旧脚本 3 次 `WM_CLOSE` 未定位，已用 C# `FindPromptWindow()` 修正）；`Verify-Cli` 23/23（`final-cli3`）；`PluginDemo.dll` 日期/时间插件显示通过；最终便携包 `dist\TaskBarPlusPlus-1.86.4-x64.zip` 1,081,524B SHA256 `2b4d2134…b64122693` 全新解压首跑 10/10。
- 最终二进制：host `D3012FFC…A169B4660`（2,182,144B）、helper `ADEAC02D…4488C137BD`（272,384B）、PromptLibrary `C64D8EFE…40ABB8EF9`（532,480B）。
- 报告副本见 `evidence/qa/supplemental-20261223/`（package-smoke、soak、helper-crash、prompt-keyboard、prompt-abnormal、cli-final、plugin）；矩阵 §7.5 与 `evidence/lead/final-gui-acceptance.md` §6 已同步。
- 仍保持“未验证”的项目见 `Acceptance-Matrix.md` §7.5 末尾：交互悬停资源对比、多屏/混合 DPI/自动隐藏/真实全屏、S0 睡眠/电池供电/独显、高对比度/深浅色主题/96 DPI/非中文、TranslucentTB+Wallpaper Engine 透明层级专项、快速捕获真实选区/Markdown 预览人工截图、高负载插件 ABI、在线插件/皮肤列表。