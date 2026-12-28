# x64 原生插件隔离与兼容测试

## 运行

先在仓库根目录执行 `pwsh -NoProfile -File scripts/build-release.ps1 -RunTests`。该命令会编译并运行本目录下的合成插件、测试控制器和上游 PluginDemo。单独重测时可执行以下命令，路径应指向本机实际使用的 ATL/MFC 目录。

```powershell
pwsh -NoProfile -File tests/plugins/run_tests.ps1 -AtlmfcRoot artifacts/toolchain/x64/Contents/VC/Tools/MSVC/14.44.35207/atlmfc
```

结果在 `artifacts/plugin-validation/test-run.log`。请勿将测试 DLL 放入实际在用的插件目录，其中包含故意中止或不返回的故障样本。用 `tests/qa/native_lifecycle.py` 的 `--plugins artifacts/plugin-validation/plugins` 可以进一步测试发行版宿主。它会复制演示 DLL 和两种故障 DLL 到独立临时目录，在独立桌面启动测试副本。

## 运行方式

- 继续使用 `include/PluginInterface.h` 的上游 ABI。默认每个 DLL 进入独立的 `TrafficMonitor.exe --plugin-worker`。启动参数只包含受限继承的通信句柄和会话值。工作进程在执行插件代码前加入由宿主持有的 Job，宿主退出后清理。它拥有普通用户权限，请只加载可信插件。
- 控制器通过代理读取最新快照，普通命令在后台等待最多 750 ms，初始化等待 1.8 s，选项窗口最多等待 120 s。资源和格式化回调超时后停止对应工作进程，避免迟到响应被误当成后续命令。
- 监控暂停后释放工作进程，恢复时先重放配置。主窗口与任务栏使用独立的绘图缓存。同类设置仅在队尾连续区间内合并，不能越过之前的绘图命令。常规命令队列达到 64 项时停止接收新常规命令，末尾配置仍允许每个键保留最后一个值。
- 新 DLL 可按需手动添加到 `[modules] trusted_inprocess_plugins`，多个文件名以 `|` 分隔。只有与显式文件名匹配的插件才使用进程内兼容路径。工作进程故障不会自动取消隔离。

## 兼容边界

支持普通文字、图表、工具提示、主界面数据、异步选项、命令和自绘。回归覆盖 ABI v2 和 v8 的测试样本。窗口原始指针、同步鼠键返回值、共享宿主设备上下文无法完整跨进程转发。部分图标使用通用图标。工作进程通过 GDI 位图返回自绘结果，不能保证与原始 D2D 逐像素一致。每个插件最多 32 项、16 条命令，自绘位图最大 512 × 256，协议字段有固定上限。插件在被终止前未写出的私有状态无法恢复。实际第三方 DLL 仍须逐个测试。
