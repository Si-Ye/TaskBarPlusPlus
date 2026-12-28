# TaskBarPlusPlus

在 **Windows 11 任务栏**查看网速和硬件负载，在正在写字的位置按 **Ctrl+Alt+空格** 调出本地提示词库。监控区使用原生任务栏子窗口，提示词面板随用随开，条目保存在本机 SQLite 数据库里。

**[下载 v1.87.2 · Windows x64](https://github.com/Si-Ye/TaskBarPlusPlus/releases/download/v1.87.2/TaskBarPlusPlus-1.87.2-x64.zip)**　[更新说明与校验文件](https://github.com/Si-Ye/TaskBarPlusPlus/releases/tag/v1.87.2)　[使用手册](README_TaskBarPlusPlus.md)

![原生任务栏监控区，两行显示上传、下载、CPU、内存、显卡和硬盘负载](evidence/review-1.87.2/screens/gpu-restart.png)

### 第一次运行

1. 将 x64 运行包**完整解压**到一个可写目录。保留三个 EXE 和随附的 INI 文件，双击 `TrafficMonitor.exe`。如果 Windows 提示缺少 `mfc140u.dll`，请安装[微软 Visual C++ x64 运行库](https://learn.microsoft.com/zh-cn/cpp/windows/latest-supported-vc-redist?view=msvc-170)。
2. 右键任务栏监控区或托盘图标打开设置。在「任务栏 → 显示指标和排序」选择项目，用 **Ctrl+↑ / Ctrl+↓** 调整顺序。布局优先使用系统按钮旁的空位，空间较窄时会压缩或暂时收起。
3. 在需要输入文字的应用中按 **Ctrl+Alt+空格**。点「新建」，输入正文，按 **Ctrl+S** 保存。下次呼出时，输入正文中的几个字即可查到。
4. 从旧版升级时，先在面板的「…」菜单备份提示词库，退出旧面板和主程序，再从新目录启动。需要随 Windows 登录启动时，在新版的常规设置中检查自启动项指向当前程序。

### 用键盘找到并使用提示词

| 搜索与选择 | 编辑与预览 |
| --- | --- |
| ![深色快捷面板，搜索框下方显示合成示例、收藏和分类入口](evidence/review-1.87.2/screens/short-dark.png) | ![浅色编辑器，将合成的项目进度模板渲染为 Markdown 预览](evidence/review-1.87.2/screens/light-preview.png) |

| 想做什么 | 操作 |
| --- | --- |
| 保存刚选中的一段文字 | 在原应用中选中文字，按 **Ctrl+Alt+Shift+P**，核对正文后保存。 |
| 调出常用模板 | 按 **Ctrl+Alt+空格**，搜索标题、正文、标签或分类，用 **↑ / ↓** 选择。 |
| 粘贴到原输入框 | 看选中行右下角的提示。显示「Enter 粘贴」时按 **Enter**；显示「Enter 复制」时按 **Enter** 复制，再到目标处粘贴。 |
| 原样复制变量 | 按 **Ctrl+Shift+C**，保留 `{{date}}` 等变量的原文。按 **Ctrl+Enter** 可在列表中复制展开后的内容。 |
| 单独使用提示词库 | 运行 `PromptLibrary.exe`。点图钉或按 **Ctrl+P** 可固定面板，方便连续整理多条记录。 |

### 在笔记本上查看 GPU

先将 GPU 利用率加入任务栏，再打开「设置 → 传感器 → GPU 采集」。**自动保护**只在需要显示负载，且能确认交流供电、节能已关闭、唯一在场的 PCI 显卡正直连物理屏幕并报告 D0 时查询。选用旧配置的用户可在此手动启用。

<img src="evidence/review-1.87.2/screens/gpu-settings.png" width="640" alt="传感器设置，GPU 采集选择自动保护，高级采集与 HWiNFO 独立开关">

读到 **0%** 表示有效的零负载。「省电」表示供电策略暂停了采集，「保护」表示当前显示条件不适合查询。切换到「全部显卡」会允许查询其他显卡，可能唤醒独显。详细条件、显存的统计范围和读数恢复方式见[传感器说明](README_TaskBarPlusPlus.md#设置与资源)。

### 数据和资源占用

- 提示词默认保存在 `%APPDATA%\TaskBarPlusPlus\prompts.sqlite3`。正文、草稿、导出和备份都是本地明文。分享模板时可在单独的库中整理要发布的示例，个人库和备份留在本机。[备份、恢复与便携模式](README_TaskBarPlusPlus.md#数据与恢复)
- 三个进程各有用途。主程序负责监控和快捷键，面板关闭后提示词进程退出，传感器助手按订阅启动和释放。显卡查询卡住时可以单独回收助手。
- 在本版五指标、1 秒刷新、三轮轮换对照中，新版**主程序与助手合计**的整机 CPU 中位数为 **0.0273%**，私有内存 **19.08 MiB**。这是单台 32 逻辑处理器设备在独立测试桌面上的结果。测试配置、采样原始记录和实际桌面观测均可复核。[v1.87.2 验收报告](evidence/review-1.87.2/验收记录.md)

### 开发与来源

使用 C++、Win32、MFC 和 Windows 系统 SQLite。Windows x64 构建需要 Visual Studio 2022 C++ 工具集 v143、匹配的 ATL/MFC、Windows SDK 和 PowerShell 7。[构建与测试步骤](README_TaskBarPlusPlus.md#来源与构建)

本项目源自 **zhongyang219** 的 [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor)，直接基座是 **Massimo Mazzariol** 的 [`fd222be` 分支版本](https://github.com/massimomazzariol/TrafficMonitor/tree/fd222be1b63d4279bcffb0115132cc8d11dfa9bc)。感谢原作者和参与任务栏、传感器及兼容性改进的贡献者。[基座贡献者说明](https://github.com/massimomazzariol/TrafficMonitor/blob/fd222be1b63d4279bcffb0115132cc8d11dfa9bc/README.md#contributors) · [Anti 996 许可证](LICENSE) · [中文许可](LICENSE_CN) · [第三方声明](THIRD_PARTY_NOTICES.md)
