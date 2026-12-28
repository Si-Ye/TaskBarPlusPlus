# 第三方组件与许可声明（TaskBarPlusPlus）

本发行包是以 **TrafficMonitor** 为基础的 Lite 构建分支（TaskBarPlusPlus），在原项目与
`massimomazzariol/TrafficMonitor` 分支基础上修改并增加提示词库、隔离传感器辅助进程等模块。
运行包内只包含本仓库构建的三个可执行文件，不包含下列第三方运行库文件（除动态链接的 Windows 系统组件外）。

## TrafficMonitor（原始项目）

- 来源：https://github.com/zhongyang219/TrafficMonitor
- 版权：Copyright (c) 2019 zhongyang219
- 许可：Anti 996 License Version 1.0（见仓库 `LICENSE`；中文说明见 `LICENSE_CN`）
- 使用方式：以源代码修改与再分发方式使用；保留原许可与版权声明。

## TrafficMonitor（massimomazzariol fork）

- 来源：https://github.com/massimomazzariol/TrafficMonitor （本仓库 `origin`）
- 许可：沿用上游 Anti 996 License Version 1.0。
- 使用方式：作为本分支的直接基线（commit `fd222be`，版本 1.86.4）。本仓库保留其 Git 历史与远端。
- 1.87.0 还选择性采用 [f6549d4](https://github.com/massimomazzariol/TrafficMonitor/commit/f6549d4a7784510caa76482334b78bf6798072e3) 中的配置原子替换和提示长度保护，并按本分支的宿主生命周期调整结束会话与失效插件回退。该提交由 Massimo Mazzariol、ff66ccff 和 eric1932 共同贡献。保留原作者信息及上游许可。

## TinyXML-2

主程序编译了仓库原有的 `TrafficMonitor/tinyxml2/tinyxml2.cpp`。作者为 Lee Thomason，项目地址为 [TinyXML-2](https://github.com/leethomason/tinyxml2)。随源代码保留的许可声明如下。

> Original code by Lee Thomason (www.grinninglizard.com)
>
> This software is provided 'as-is', without any express or implied
> warranty. In no event will the authors be held liable for any
> damages arising from the use of this software.
>
> Permission is granted to anyone to use this software for any
> purpose, including commercial applications, and to alter it and
> redistribute it freely, subject to the following restrictions:
>
> 1. The origin of this software must not be misrepresented; you must
> not claim that you wrote the original software. If you use this
> software in a product, an acknowledgment in the product documentation
> would be appreciated but is not required.
>
> 2. Altered source versions must be plainly marked as such, and
> must not be misrepresented as being the original software.
>
> 3. This notice may not be removed or altered from any source
> distribution.

## Microsoft Visual C++ / MFC / ATL

- 主程序使用 MSVC v143、MFC 和 ATL。主程序和传感器助手动态依赖 MSVC x64 运行库，主程序还依赖 `mfc140u.dll`。提示词库使用静态 C 运行库和 Windows 系统组件。
- 发行包不附带 Microsoft 的运行库 DLL。缺少相关组件时请安装 [Microsoft Visual C++ v14 x64 Redistributable](https://learn.microsoft.com/zh-cn/cpp/windows/latest-supported-vc-redist?view=msvc-170)。
- 如另行分发编译器运行库文件，请遵守 Visual Studio 的可再分发组件许可。

## SQLite（经 Windows 自带 winsqlite3.dll）

- 提示词库（PromptLibrary.exe）通过 Windows 10 1511+ / Windows 11 自带的 `winsqlite3.dll` 访问本地 SQLite 数据库。
- 运行包不复制或分发 SQLite 库文件；SQLite 本身为 Public Domain。
- 数据库文件位于 `%APPDATA%\TaskBarPlusPlus\prompts.sqlite3`（可用 `--db` 覆盖）。

## Windows 系统 API

- PDH（性能数据助手）、powrprof、WMI/Win32、UI Automation、DWM、Shell 等均为 Windows 操作系统组件，运行包不另行分发。

## 未包含在 Lite 运行包中的仓库内第三方组件

仓库的完整温度构建（非本 Lite 发行包）可能引用 `OpenHardwareMonitorApi/` 下的第三方程序集
（如 LibreHardwareMonitorLib、RAMSPDToolkit、HidSharp、PawnIO 相关组件等），其版权与许可
见该目录 `ReadMe.txt` 及各项目页面。本 Lite 构建不链接、不加载、不随包分发这些组件。

## 可选数据和交互参考

- [HWiNFO](https://www.hwinfo.com/forum/threads/shared-memory-interface-v2.1032/) 由用户自行安装和授权。默认不读取其共享数据。本包不提供该软件、驱动或其许可。
- 快捷面板的搜索、键盘选取和固定操作参考 [EcoPaste](https://github.com/ayangweb/EcoPaste) 与 [PowerToys Command Palette](https://learn.microsoft.com/en-us/windows/powertoys/command-palette/overview) 的使用方式，界面由本项目用 Win32 实现。未分发这两个产品的代码、图标或运行时。
- 使用 Windows 自带的系统字体、Segoe Fluent Icons 和 RichEdit。发行包不包括字体和控件文件。

## 提示词库内容

提示词库中用户创建或导入的内容归创建者所有；本工具只在本地保存与展示，不会上传。
