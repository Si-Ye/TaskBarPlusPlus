# 验收矩阵（计划 §7 逐条）

- 候选：`feat/qa-verification` 工作树 `artifacts/wt/e-qa`，HEAD `fbc7107`（= master `477d66c` 的合并；lead 后续合并 A 任务栏改动后 SHA 会变化，届时需重跑非桌面项与桌面项）。
- 基线：`fd222be`；计划文档：`TaskBarPlusPlus-DeepSeek-开发计划.md` §7（第 115–136 行）。
- 环境与限制：本阶段 QA 只做非桌面验证（CLI、单元测试、静态配置、证据整理）；所有桌面/GUI、真实输入、睡眠电源、显示主题项均由 lead 作为唯一桌面操作人验收，未跑的一律标“未验证”，不以单元测试或旧冒烟冒充通过。
- 时间：2026-12-22 夜间至 2026-12-23 01:15（Asia/Shanghai）。

## 7.1 场景逐条

| §7 场景 | 判定 | 已得证据 | 未覆盖 / 最小补证动作 |
| --- | --- | --- | --- |
| 任务栏输入（连续左键/双击/右键、切前台、多次开关设置、系统按钮可点） | **未验证** | 无真实输入验收证据；仅 `tests/qa/Get-TaskbarSnapshot.ps1` 可用于记录窗口几何 | lead 在独占桌面时段对候选 `TrafficMonitor.exe` 连续点击/双击/右键、切换前台窗口、开关设置并截图；记录进程稳定、菜单可点、开始/搜索等系统按钮响应 |
| 几何与恢复（居中/左对齐、小组件、空间不足、多屏混合 DPI、自动隐藏、全屏、Explorer 重启、托盘恢复） | **未验证** | 基线有窗口快照能力（`evidence/baseline/baseline-report.md` §3 仅基线采样的几何记录，不是候选验收）；`Get-TaskbarSnapshot.ps1 -OutJson` 可采父子 HWND/矩形/DPI | lead 在候选上逐一改布局/DPI/自动隐藏，跑一次真实 `explorer.exe` 重启并确认重新绑定 HWND、不出现重复窗口/托盘丢失；A 模块集成后补测 |
| 睡眠、电源与独显（S0 待机唤醒、AC/DC、独显休眠/唤醒/回落、GPU 查询路径不初始化独显） | **未验证** | 静态审查：安全路径 `TrafficMonitorSensors.exe` 仅用 PDH/powrprof/Win32（`TrafficMonitor/Sensors/TrafficMonitorSensors.vcxproj` 独立工程，不链接 NVML/D3D/LHM）；`lead-smoke-sensors.log` 只证明默认关闭/显式启用流程与可用/不可用标记 | 需要真实 S0 待机/唤醒事件记录（`powercfg /sleepstudy` 或事件日志）、接/拔电源两轮；无第二屏/电池/独显观测链路时按计划标“未验证”并写阻塞；可用 HWiNFO/NVML 进程/句柄对照确认候选未加载独显库 |
| 配置与提示词（改配置退出重启回读、提示词增删改查/搜索/分类/标签/收藏/Markdown/模板/复制粘贴/导入导出/自动保存/备份还原/迁移、异常结束与落盘状态） | **部分通过（非 GUI 部分通过；GUI 全流程未验证）** | 通过：`evidence/qa/cli-run/report.md`（selftest 43/0、CLI 导入导出、冲突 skip/duplicate、备份/恢复含坏备份拒绝与恢复后内容核对；PromptStoreTests 401/0，exit 0）；`evidence/qa/config-run/report.md`（自动更新关闭与 `[modules]` 配置契约 PASS 6 / WARN 3 / FAIL 0） | 未验证：真实 GUI 中的编辑/即时搜索/分类标签/模板渲染/快速保存（UIA TextPattern 与剪贴板回退）/自动保存状态、强制结束进程后的草稿与已落盘数据、旧库迁移、GUI 下读回刚保存的模块设置。补证：lead 用合成数据做两轮 GUI 流程 + 中途 `Stop-Process -Force` 重启后核对，再用 `tests/qa/Verify-Config.ps1 -ConfigFile <新配置>` 跑一次落盘审计（当前只能审计旧 `baseline-runs/smoke-modules/config.ini`，其 `check_update_when_start=true` 来自 5ff765f 之前旧 exe，属旧产物证据） |
| 模块与插件（多轮启停监控/提示词；监控关闭时采样/PDH/定时器/线程退出；提示词禁用撤销热键与释放子进程；高级采集崩溃后核心可用；兼容插件回归） | **部分通过（模块冒烟通过；插件回归未验证）** | 通过：`evidence/qa/smoke-lead/lead-smoke-prompt.log`（热键打开提示词、禁用后热键不响应且面板关闭、重启用恢复、关闭监控后宿主仍存活并恢复、退出后残留为 0、缺失 exe 时不崩溃且不误拉面板）；`lead-smoke-sensors.log`（启用后 1 个 helper、状态对话框 3 行、禁用后 helper 0、重新启用 1、宿主退出后 helper 0）；`tests/sensors` 的 `client_test` 覆盖假 helper 崩溃/超时/重启（`evidence/qa/cli-run/report.md` 行 sensor-suite）。注：这些冒烟来自 00:45–00:47 的候选构建（见 `evidence/qa/smoke-lead/lead-build-release.log`，运行时 exe 哈希与 QA 重建件不同，因构建时间戳/路径差异，需以最终 SHA 复验） | 未验证：真实 `TrafficMonitorSensors.exe` 中途强杀后的核心存活与自动恢复、多轮启停的资源趋势、插件 ABI 与 PluginDemo/既有插件回归。补证：lead 在最终候选上对 helper 进程 `Stop-Process -Force` 观察主程序、再做 ≥5 轮模块开关并记录句柄/线程；加载一个既有兼容插件验证 |
| 资源（官方 Lite / 基座 Lite / 新版本同条件三方对比、空闲/显示/交互；提示词与高级采集单列） | **基线通过；候选未验证** | 已通过（阶段 0 基线）：`evidence/baseline/baseline-report.md`（正式采样 `artifacts/baseline-runs/formal-20261222`，官方与基座各 3 轮，119 样本/轮；局限见报告 §6：桌面非空闲、样本量不支持精细结论）+ `evidence/baseline/execution-receipt-1.md`；工具：`Measure-Process.ps1`、`Run-BaselineComparison.ps1`、`Summarize-Baseline.ps1` | 候选（含提示词与高级传感器单列）尚未做同条件三轮采样；`lead-smoke-sensors.log` 仅有一个 helper 点测（`cpuDelta=0.047s ws=15.25MB threads=6`），不能替代资源验收。补证：待最终候选冻结后由 lead 在独占桌面跑 `Run-BaselineComparison.ps1`（覆盖 3 个 exe + 提示词开/关 + 高级采集开/关），另做 30 分钟长时留驻观察 |
| 安装与显示兼容（干净便携目录运行、配置保存/重启/退出清理；深浅色/强调色/键盘/高对比度/TranslucentTB/Wallpaper Engine 实查） | **未验证（构建脚本已通过，运行与显示未验证）** | 构建：`evidence/qa/smoke-lead/lead-build-release.log`（scripts/build-release.ps1 于 00:55 成功构建宿主/helper/PromptLibrary 并跑完 selftest+prompt+sensor 测试；`evidence/qa/cli-run/report.md` 为 QA 独立重建的 PromptLibrary 与测试）；`scripts/package-release.ps1` 存在但**未执行过** | 未验证：从全新便携目录启动（不依赖 Bin 外的 dll）、在干净目录改设置→退出→重启读回→退出无残留；主题截图（浅/深/长标题/DPI 缩放/高对比度）、键盘操作路径、系统主题切换实时生效、TranslucentTB/Wallpaper Engine 共存透明层级；打包脚本实跑（当前未产出 dist 目录）。补证：lead 执行 `scripts/package-release.ps1` 并解压到新目录启动实测 + 各主题截图 |

## 7.2 采样约定执行情况

| 约定 | 状态 | 说明 |
| --- | --- | --- |
| 预热 30 s / 采样 120 s / 至少 3 轮 / 交错顺序 | 基线已执行；候选未执行 | `formal-20261222` 按 30/120/3 轮交错；候选欠。 |
| 同指标、同刷新、同桌面与电源状态，记录 SHA/配置 | 部分 | 基线报告 §1–§2 已记录；候选的最终 SHA、配置与电源状态待冻结后记录。 |
| 按进程汇总 CPU/私有字节/工作集/线程/句柄/GDI/USER/I/O，含子进程与短命实例 | 工具就绪，候选待跑 | `Measure-Process.ps1` 已覆盖；需要在跑 `Run-BaselineComparison.ps1` 时一同采集 helper/提示词进程。 |
| 长时 30 分钟稳定与多轮模块开关，记录增长趋势 | 未验证 | 待 lead 在候选上执行。 |
| 基线数字仅作数量级参照 | 已遵守 | 不在本矩阵宣称候选性能结论。 |

## 7.3 非 §7 场景的独立验证汇总（本轮新增）

| 场景 | 判定 | 证据 |
| --- | --- | --- |
| CLI 正常与失败路径（缺失 exe、坏 JSON、缺失库、坏备份、未知参数） | 通过 | `evidence/qa/cli-run/report.md`（23 项全过；`RESULT passed=23 failed=0 flaky=0`，exit 0） |
| PromptLibrary selftest / PromptStoreTests / 传感器单元测试 | 通过（带已知抖动备注） | 同上；`known-flake-pdh-run/` 记录 `pdh_lazy_test` 偶发失败现场，重试开关 `-SensorRetry` 透明标注 |
| 自动更新禁用与模块配置读写契约（静态） | 通过（含 3 条 WARN 残留） | `evidence/qa/config-run/report.md`（PASS 6 / WARN 3 / FAIL 0，exit 0）：`CommonData.h:353` 默认 true、`GeneralSettingsDlg.cpp:275,492` 仍显示复选框、旧 smoke 配置 `check_update_when_start=true` |
| 隔离 helper 启停/状态面板冒烟 | 通过（lead 执行；候选时点见上） | `evidence/qa/smoke-lead/lead-smoke-sensors.log` |
| 提示词热键启用/禁用与缺失 exe 冒烟 | 通过（lead 执行；候选时点见上） | `evidence/qa/smoke-lead/lead-smoke-prompt.log` |

## 7.4 Lead 最终复核与证据索引（2026-12-23 02:46，`e477731` + PdhQuery 瞬态重试）

> 说明：本表 7.1–7.3 的“未验证/待办”为 QA 01:15 时点；其后 lead 已补齐下列项目，未补项目明确列入“仍未验证”。

| 项目 | 最终判定 | 证据 |
| --- | --- | --- |
| 候选构建与哈希 | 通过 | `Bin\x64\Release (lite)\TrafficMonitor.exe` 2,182,144B SHA256 `2C3618CE05CC199A3048C880B941E4EFBEE2662F25C54C4448FDBF6333B23F9A`；helper `ADEAC02D…37BD`；PromptLibrary `5BEAFAAE…BF98`（`scripts/build-release.ps1` EXIT=0；`artifacts\build-release-final.log`） |
| 便携包与全新解压首跑 | 通过 | `dist\TaskBarPlusPlus-1.86.4-x64.zip` 1,081,248B SHA256 `34EBD1EF7B7456403ED9F154D8160F0B18FAA4F158D275384E3000FAF985A765`（README 更新后重打包）；`artifacts\pkg-smoke-final`：11 文件、自动生成 `config.ini`、任务栏窗口 visible rect=2,1550,259x40、退出无残留；`pkg-smoke-final3` 校验 11 文件哈希与 `SHA256SUMS.txt` 一致（bad=0）（`evidence/lead/final-gui-acceptance.md` 补充节） |
| CLI/单元/传感器/PDH 套件 | 通过 | `tests\qa\Verify-Cli.ps1` 22/22（`artifacts\qa-runs\final-cli2\report.md`）：prompt-cli 全过、PromptStoreTests 401/0、sensor-suite ALL TESTS PASSED；PDH 瞬态重试修复后 CPU 负载下 `pdh_lazy_test` 15/15 |
| 配置审计（自动更新禁用、热键、模块默认、残留框） | 通过 | `tests\qa\Verify-Config.ps1` PASS 9 / WARN 0 / FAIL 0（`evidence/lead/config-final/report.md`）；`tests\qa\QA-Review.md` Lead 补充 |
| 三方资源对比（官方/基座/候选） | 通过（见报告范围与归因） | `evidence/lead/candidate-comparison-final.md`（`artifacts\baseline-runs\candidate-final3`；最终哈希 2C36…，3 轮×3 版本交错 30s+120s，119 样本/轮）；只覆盖默认模块关闭、同配置同刷新；提示词打开/关闭、高级采集开/关、交互负载、30 分钟长时未做完整对比（仅点测） |
| 真实 GUI：任务栏渲染/右键菜单/提示词库输入保存复制/重启回读/菜单启停/真实键盘热键/Explorer 重启恢复 | 通过（构建 `6F3D…`，与最终仅 PdhQuery 重试/文档/脚本差异） | `evidence/lead/final-gui-acceptance.md` §2–§3 与 5 张截图；最终构建复验：包首跑、`Verify-Cli` 22/22；热键默认 Ctrl+Alt+P 在本机被占用 → Ctrl+Shift+P 实测可用 |
| 模块冒烟（WM_HOTKEY 启停提示词、监控开关、helper 启停/状态窗、缺失 exe 不误开） | 通过 | `artifacts\lead-smoke-prompt2.log`（EXIT=0，最终候选）；`evidence/qa/smoke-lead/lead-smoke-sensors.log`；`tests\qa\QA-Review.md` |
| 自动更新禁用代码路径 | 通过 | `CommonData.h:364` 默认 false；`GeneralSettingsDlg.cpp:276-278` 初始化强制 false 并隐藏复选框；保存强制 false；`54dcfa3` 的 `CheckUpdateInThread` 早退（归因实验 02:37：候选未加载 WINHTTP.dll） |

仍未验证（按计划须实机/人工）：真实前台选区快速保存（UIA/剪贴板回退）、PromptLibrary 强杀恢复、helper 强杀后核心存活与回收、插件 ABI/既有插件回归、睡眠/S0 唤醒/电源切换/独显（GPU 查询路径）、多屏/混合 DPI/自动隐藏/真实全屏、浅色/高对比度/主题/强调色截图、30 分钟长时与 ≥5 轮模块开关资源趋势、提示词打开/关闭与高级采集开/关的完整三方资源对比、TranslucentTB+Wallpaper Engine 透明层级专项。

## 7.5 Lead 收尾补充实测（2026-12-23 14:00–19:22）

> 说明：本节覆盖 §7.4“仍未验证”中的部分项；§7.4 记录的构建哈希/zip 为历史值，最终构建与包以本节为准。

- 最终二进制（当前源码重建）：host `Bin\x64\Release (lite)\TrafficMonitor.exe` 2,182,144B SHA256 `D3012FFC601A1EB4C6443C208ECE5D77EA4E3B9BE6FDD6FE999DDF8A169B4660`；helper `Bin\x64\Release\TrafficMonitorSensors.exe` 272,384B `ADEAC02DE511D0FBF1AEBA4D543D082F6E1C0688A4BC6CA3A2E8DD4488C137BD`；`Bin\x64\Release\PromptLibrary.exe` 532,480B `C64D8EFEB37EEDA6EA1087B5E226E4ABD4F88BF882E946E7E60AB7404ABB8EF9`。
- 便携包：`dist\TaskBarPlusPlus-1.86.4-x64.zip` 1,081,524B SHA256 `2b4d2134709f98b98ec731fcc08f1fd270dda11c842e6417371ea8db64122693`；全新解压首跑 10/10 通过（`evidence/qa/supplemental-20261223/package-smoke/report.md`）：11 文件、`SHA256SUMS` 全一致、首跑自动生成 `config.ini`（5,630B，`check_update_when_start=false`）、任务栏窗口 `visible=True rect=2,1550,259x40 parent=0x20356 owner=0x421108`、`WM_CLOSE` 后 8 秒内退出、无残留进程。

| 补充项目 | 判定 | 证据 |
| --- | --- | --- |
| 30 分钟长时驻留与模块周期开关 | 通过（必需项 13/13；信息项 0/1 为旧 soak 测试脚本 `FindWindowW($null)` 缺陷致 3 次显式 WM_CLOSE 未定位，非宿主 33669 关闭路径失败） | `evidence/qa/supplemental-20261223/soak/soak-report.md`、`soak-events.log`、`soak-summary.json`、`snapshot-start/end.json`；原始 `artifacts/soak-final/`（1,782 主机样本，CSV 4,108 行，17 个 WM_COMMAND 全部 post=True；窗口几何全程 2,1550,272x40；WS 均值 42.98→45.08MB、私有 11.81→12.28MB、句柄 480.3→485.3、线程 9.4→7；PromptLibrary 4 实例、Sensors 3 实例均按开关退出/重启、无残留） |
| helper 强杀自动恢复 | 通过 5/5 | `evidence/qa/supplemental-20261223/helper-crash/report.md`：宿主 D3012FFC，强杀 Sensors pid 62664 后 1117ms 新 helper 54532 自动出现且父进程=宿主 23068，宿主存活，优雅退出无残留；依赖 `TrafficMonitor.cpp` 移除 `PollAdvancedSensors` 中 `!IsRunning()` 早退 |
| 提示词 GUI 纯键盘全流程 | 通过 18/18 | `evidence/qa/supplemental-20261223/prompt-keyboard/report.md` + `results.json`：Ctrl+F 聚焦搜索并过滤、Ctrl+N 新建、Tab 顺序 106…111→113(保存)→114(删除)→115(复制)→101…、编辑框/预览 Tab 不再被困（消息循环 `GetNextDlgTabItem`），Unicode/多行/`{name}` 字面量输入并导出核对、保存后删除按钮由禁用恢复可聚焦 |
| 提示词异常结束与故障 | 通过 17/17 | `evidence/qa/supplemental-20261223/prompt-abnormal/report.md`：强杀 GUI 后导出与杀前一致、SQLite 备份/恢复（含回滚文件）、独占锁 exit=1 可恢复、损坏库 exit=1 且文件不变、坏路径错误码 3、无残留 |
| 最终 `Verify-Cli` | 通过 23/23（0 失败 0 flaky） | `evidence/qa/supplemental-20261223/cli-final/report.md`（原件 `artifacts/qa-runs/final-cli3/`）：prompt-cli、PromptStoreTests 401/0、sensor-suite（含 PdhQuery 8×100ms 瞬态重试后 `pdh_lazy_test`）全过 |
| 插件兼容回归（PluginDemo.dll） | 通过（日期/时间插件项显示） | `evidence/qa/supplemental-20261223/plugin/`：`[task_bar] tbar_display_item=0`、`plugin_display_item=uQI0sH6a,B3tkxi5d`，任务栏窗口 rect=2,1557,214x26 visible parent=Shell_TrayWnd owner=主窗，截图 `taskbar-plugin2.png` 显示“日期2026/12/23 时间19:09”；首次误把配置追加进 `[other]` 的对照 snapshot/截图同存 |
| 模块冒烟（最终稿复核范围） | 通过 | `evidence/lead/final-gui-acceptance.md` §2–§4（真实右键菜单/热键/Explorer 重启）；提示词/监控开关与 helper 启停已由宿主编译与上述脚本覆盖 |
| 默认模块关闭三方资源对比 | 通过（见局限） | `evidence/lead/candidate-comparison-final.md`；对比运行时候选为 `2C3618CE…`，最终 `D3012FFC…` 仅多 `PollAdvancedSensors` 重启触发修正，未重跑三方对比 |

**仍未验证**：真实鼠标悬停交互负载的三方资源对比（`Invoke-TaskbarHover.ps1` + `Run-CandidateComparison.ps1 -InteractiveHover` 已备未跑）；多屏/混合 DPI、自动隐藏、真实全屏；S0 睡眠唤醒、电池供电及独显是否被探测/初始化；运行中切换高对比度/深浅色主题、96 DPI、非中文语言；TranslucentTB + Wallpaper Engine 透明层级专项；Markdown 预览/模板渲染/快速保存真实前台选区的人工截图验收；高负载插件 ABI 回归；皮肤/插件列表在线获取（已禁用自动更新，未实测该路径）。