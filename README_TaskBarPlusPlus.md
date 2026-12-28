# TaskBarPlusPlus 1.87.2 · Windows 11 x64

原生任务栏监控和本地提示词库。主程序使用 C++、Win32 和 MFC，快捷面板按需启动，数据保存在本机 SQLite。无需账户、大模型密钥、管理员权限或浏览器运行时。

[返回首页](README.md) · [下载正式版](https://github.com/Si-Ye/TaskBarPlusPlus/releases/tag/v1.87.2) · [常用操作](#常用操作) · [数据与恢复](#数据与恢复) · [设置与资源](#设置与资源)

## 本次更新

- 提示词面板先载入列表或草稿，再按显示器缩放和实际高度选择弹出位置。窗口与子控件同步绘制后才解除遮蔽。短列表不会先在上方弹出，再跳到下面。
- GPU 利用率增加“自动保护”。当用户选中了 GPU 且符合接屏和供电条件时，由现有的独立采集助手读取系统计数器。设置中的“传感器”页可以看到读数或暂停原因。
- 保存冲突尚未处理时，面板拒绝新的转发请求。关闭或隐藏最后一个需要 GPU 的窗口时，自动采集随之停止。

## 第一次使用

1. 将整个 ZIP 解压到自己可写的文件夹。保留同目录的三个 EXE、`global_cfg.ini` 和 `default_config.ini`。如果提示缺少 `mfc140u.dll` 或 `VCRUNTIME140.dll`，请安装微软官方 [Visual C++ v14 x64 运行库](https://learn.microsoft.com/zh-cn/cpp/windows/latest-supported-vc-redist?view=msvc-170)。
2. **从旧版升级时先备份原提示词库，退出旧面板和旧宿主。** 旧版不认识新版的同库写入锁。建议解压到新目录，保留旧目录作回退。新安装默认启用快捷键和任务栏单击入口，已有 `config.ini` 沿用原设置。
3. 双击 `TrafficMonitor.exe`。首次运行默认只显示任务栏监控和托盘图标，每秒刷新上传、下载、CPU、内存和硬盘占用。右键监控区或托盘图标打开设置。任务栏空间不够时可从托盘进入。
4. 在输入框内按 **Ctrl+Alt+空格**，或单击监控区。直接输入关键字，按 ↑、↓ 选择。看选中行右下角的“Enter 粘贴”或“Enter 复制”再按回车。双击列表项执行相同操作。想只用提示词库可直接运行 `PromptLibrary.exe`。

新面板会靠近输入位置或指针，拖动标题区可移动，拖动边框可调整大小。浏览时切换到其他应用会收起面板。点图钉可保持打开。编辑内容时切换窗口会保留编辑器。

## 常用操作

### 做一个可重复使用的周报模板

1. 按 **Ctrl+Alt+空格** 呼出面板，再按 **Ctrl+N**。标题填「周报提纲」，分类填「写作」，标签填「周报, 模板」。
2. 将下方示例粘贴到正文，按 **Ctrl+S** 保存。在编辑器按 **Ctrl+E** 切换 Markdown 预览。
3. 回到目标输入框，再次呼出面板，搜索「周报」。按 **Ctrl+Enter** 复制展开日期的正文；若准备把模板分享给同事，用 **Ctrl+Shift+C** 复制带变量的原文。

```markdown
## 周报 · {{date}}
- 本周完成的工作：
- 需要协助的事项：
- 下周计划：
```

![合成周报样例在原生面板中的 Markdown 预览](evidence/review-1.87.2/screens/light-preview.png)

### 快捷键速查

| 要做什么 | 操作 |
|---|---|
| 新建 | 点右上角“新建”或按 Ctrl+N。标题可空，填写正文后可保存。 |
| 快速保存所选文本 | 在原应用中选中内容，按 Ctrl+Alt+Shift+P。仅尝试读取标准文本框或辅助功能接口提供的选区。 |
| 从剪贴板新建 | 在列表按 Ctrl+Shift+V 或点“…”中的对应命令。只在明确操作时读取文本，无剪贴板历史监听。 |
| 查找和筛选 | Ctrl+F 回到搜索，支持标题、正文、分类和标签。可切换“收藏”、分类或标签。 |
| 收藏或编辑 | Ctrl+D 切换收藏，Ctrl+E 编辑。编辑中 Ctrl+E 切换 Markdown 预览。 |
| 使用条目 | Enter 或双击。Alt+1 至 Alt+9 使用当前可见的对应条目。Ctrl+Enter 在列表复制展开后的正文。 |
| 复制原文 | Ctrl+Shift+C 保留原始内容和变量。右键菜单也能使用。 |
| 保存 | 编辑时 Ctrl+S 保存，Ctrl+Enter 保存并返回。正文中 Enter 换行，Tab 移至保存。 |
| 固定或离开 | Ctrl+P 切换固定。Esc 逐层退出预览、编辑、搜索或面板。 |

复制会写入 Windows 剪贴板。向标准 Edit 输入框粘贴时直接替换选区，保留撤销。其他目标可能需要通过剪贴板和 Ctrl+V。程序会核对原窗口、进程和焦点。若目标已变化、权限受限或无法确认，请使用“复制”再手动粘贴。快速捕获不模拟 Ctrl+C。读取不到选区时，可直接输入或主动粘贴。快捷键冲突时请在“设置 → 提示词”更换呼出组合，也可用托盘菜单。

支持 `{{date}}`、`{{time}}`、`{{datetime}}` 和 `{{selection}}`。最后一项使用本次明确捕获的文本，无选区时展开为空。`\{{date}}` 会保留字面量。展开超限时可复制原文。预览只处理常用 Markdown，长文只预览开头 20 万个 UTF-16 单元，不下载图片或运行脚本。单条正文上限 100 万个 UTF-16 单元。带逗号的单个标签可用英文双引号包围，例如 `"a,b", 周报`。

## 数据与恢复

**换电脑时**，在旧面板的「… → 备份提示词库」保存 SQLite 备份，将备份放到自己可访问的位置。在新电脑打开面板，选择「… → 从备份恢复」。若新电脑已有条目，先备份该库。希望合并两边的条目时，可选 JSON 导出和导入，并指定重复项处理方式。

要先演练恢复，可在程序目录打开 PowerShell，选择一个**尚未使用**的测试库文件名。下面的备份命令使用默认库；原库使用了自定义路径时，请给第一条命令也传入相应的 `--db`。

```powershell
.\PromptLibrary.exe --backup ".\library-backup.sqlite3" | Out-Host
if ($LASTEXITCODE -ne 0) { throw '备份失败，请检查保存位置。' }
.\PromptLibrary.exe --db ".\restore-check.sqlite3" --restore ".\library-backup.sqlite3" | Out-Host
if ($LASTEXITCODE -ne 0) { throw '恢复失败，请检查备份文件和目标库。' }
.\PromptLibrary.exe --db ".\restore-check.sqlite3"
```

打开测试库后，核对一条含多行正文的条目、标签和收藏。数据库备份与 JSON 导出都可能包含全部提示词，分享问题报告时请使用新建测试库中的虚构条目和应用窗口局部截图。

- 启动时若无法读取已有的 `config.ini` 或 `global_cfg.ini`，程序会提示并停止启动。先解除文件占用或从备份恢复配置，再重新打开。普通配置保存失败时会保留原文件。
- 默认库为 `%APPDATA%\TaskBarPlusPlus\prompts.sqlite3`，与程序目录分开。内容、备份和草稿均为本地明文，请自行保护文件。删除软件目录不会删除默认库。
- 连续编辑约每秒写一次恢复草稿，停止输入约 1.2 秒后尝试保存正文。写入成功后清理草稿。发生崩溃时可能丢失最近尚未写入的输入。下次打开同一个库时，可将恢复内容作为新条目保存。
- “…”可导入或导出 JSON、备份及恢复 SQLite。恢复会替换当前库并保留原库副本。执行命令行导入或恢复前请关闭对应库的面板。遇到数据库损坏，保留文件，用健康的 SQLite 备份恢复。
- `global_cfg.ini` 中的便携模式只决定宿主配置目录。要让宿主使用配置目录中的库，请在宿主退出时向 `config.ini` 的 `[modules]` 写入 `portable_prompts = true`。不会自动迁移既有数据。单独启动面板时仍默认使用 AppData，可用 `--db` 显式指定。

```powershell
.\PromptLibrary.exe --new
.\PromptLibrary.exe --db ".\单独的库.sqlite3"
.\PromptLibrary.exe --export ".\提示词.json"
.\PromptLibrary.exe --import ".\提示词.json" --on-conflict skip
.\PromptLibrary.exe --backup ".\备份.sqlite3"
```

## 设置与资源

![传感器设置示例，显示自动保护开关及当前 GPU 读数](evidence/review-1.87.2/screens/gpu-settings.png)

- **任务栏**可设置优先位置、显示指标和排序、网格行数、间距压缩及刷新周期。选中指标后可用 Ctrl+↑ 或 Ctrl+↓ 调整顺序。程序使用系统任务栏子窗口，空间不足时压缩或暂时收起。不会用桌面浮窗替代嵌入。
- **GPU 利用率**可在“任务栏 → 显示指标和排序”中添加。新配置默认使用“传感器 → GPU 采集 → 自动保护”。旧配置原先的关闭选择会保留，升级后可手动选择自动保护。利用率取当前直连显卡最忙引擎的占用率。只有需要数据时才会启动共享采集助手 `TrafficMonitorSensors.exe`。
- **自动保护**需要交流供电、节能模式关闭、唯一在场的 PCI 显卡、直接连接的物理显示路径及 Windows 报告的 D0 状态。核显和独显同时在场、远程会话或路径不明时显示“保护”。使用电池或节能模式时显示“省电”。供电、显示或可见性变化时重新判断。“等待”表示准备首个读数，“无值”表示计数器当前不可用。这些状态都不等于 0%。真机休眠独显和电池条件仍未验证。
- **关闭**停止 GPU 利用率和显存计数器。**全部显卡**允许查询所有显卡，有唤醒独显的风险。只有同时开启高级采集才会读取选中的显存指标。显存是所有显卡合计。高级采集和 HWiNFO 共享数据默认关闭，温度和功耗只使用已有的共享读数。不安装驱动，不启动或配置 HWiNFO。ACPI 热区温度不能代表 CPU 核心温度。
- **提示词**可单独关闭全局快捷键和单击入口。关闭面板后提示词进程退出。单独打开提示词库无需保持监控开启。
- **外观**可调整字体、颜色、项目间距、高亮阈值和系统配色。**更多**保留上游高级选项、网络、历史流量及插件管理。主程序自动更新下载已禁用。
- 只加载可信的 x64 插件。默认每个 DLL 运行在独立的 `TrafficMonitor.exe --plugin-worker` 进程中，暂停监控后释放。隔离用于降低崩溃影响，插件仍有当前用户权限。需要宿主窗口句柄或同步回调的旧插件可能受限。为兼容可信插件，可在 `[modules]` 指定 `trusted_inprocess_plugins = Example.dll|Other.dll`。该选项会让这些插件直接进入宿主，失去进程隔离。

## 来源与构建

保留 [zhongyang219/TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 的作者信息和 Anti 996 许可证，以 [massimomazzariol/TrafficMonitor](https://github.com/massimomazzariol/TrafficMonitor) 的 `fd222be` 为直接基座。许可文件为 `LICENSE`、`LICENSE_CN` 和 `THIRD_PARTY_NOTICES.md`。`VERSION.txt` 记录构建输入摘要，`SHA256SUMS.txt` 覆盖其余运行文件，ZIP 同目录提供整包 SHA-256。

从完整仓库构建需要 Windows 11 x64、PowerShell 7、Visual Studio 2022 C++ 工具集 v143、匹配的 ATL/MFC 和 Windows SDK。若本机已装编译器但缺少 ATL/MFC，可先运行 `pwsh -NoProfile -File scripts/prepare-atlmfc.ps1`，按本机 VS 目录清单验证后解压到项目内。

```powershell
pwsh -NoProfile -File scripts/build-release.ps1 -RunTests
pwsh -NoProfile -File scripts/package-release.ps1 -OutDir artifacts/my-release
```

源码中的 `evidence/review-1.87.2/验收记录.md` 列出本版实测、修复前后的对照和未验证项目。完整工作区保留此前的历史记录。
