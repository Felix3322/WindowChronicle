# 窗口足迹（WinUI）

本地 C# WinUI 3 窗口记录器。默认启动后立即记录一次，之后每 5 分钟记录；频率可在界面中改为 1–1440 分钟。

每次记录包含：

- 完整虚拟桌面截图；
- 每个可见、有标题的顶层窗口标题、进程名、进程命令行、位置和独立截图；
- 文件资源管理器每个 Tab 的路径与选中状态；
- `windows.txt` 和结构化 `snapshot.json`。

界面还提供：立即记录、暂停、登录自启动、历史保留天数、任意记录预览，以及“阻止关机 / 重启 / 注销”开关。

## 使用

直接运行 `WindowChronicle.exe`。它是 x64 自包含单文件，不读取系统级 .NET 安装或注册，因此不会再因全局 .NET 注册异常弹出“未找到 .NET”。首次运行会复制到：

```text
%LOCALAPPDATA%\WindowChronicle\App\WindowChronicle.exe
```

记录保存在：

```text
%LOCALAPPDATA%\WindowChronicle\Records\yyyy-MM-dd\yyyyMMdd-HHmmss-fff\
```

每次记录目录包含：

```text
desktop-full.jpg
windows.txt
snapshot.json
windows\window_*.jpg
```

若上次运行未正常结束，下次启动会立即弹出“异常恢复”预览，并显示最近一次记录。正常启动可从“预览记录”选择任意历史快照。

## 设置说明

- 历史保留天数为 `0` 时永久保留；大于 `0` 时，每次成功记录后删除日期早于保留窗口的日目录。
- “阻止关机 / 重启 / 注销”默认关闭。开启后程序会拒绝普通的 Windows 会话结束请求并注册可见的阻止原因；用户选择强制关机、系统关键关机、断电和蓝屏仍无法被应用阻止。
- 磁盘剩余空间低于 512 MB 时保留标题、命令行和路径，但跳过截图。
- 某些受保护进程的命令行可能因访问权限而为空；安全桌面、DRM 内容、部分最小化窗口也可能无法截图，状态会写入 `snapshot.json`。

## 兼容性

- Windows x64；最低目标 Windows 10 2004（19041）。
- 资源管理器多 Tab 记录需要带 Tab 的 Windows 11 文件资源管理器；旧版资源管理器按窗口记录路径。
- .NET 8 与 Windows App SDK 2.4 已嵌入 EXE。

需要更老系统时使用纯原生 C++/Win32 的 `WindowChronicleLite.exe`；Lite 不需要 .NET、WinUI、Windows App Runtime 或 VC++ Redistributable。

## 构建

安装 .NET 8 SDK 后运行：

```powershell
.\build.ps1
```

`Test-StandaloneExe.ps1` 会把成品单独复制到项目外的空目录，并把 `DOTNET_ROOT` 指向不存在的位置后启动界面，用来防止重新引入框架依赖问题。
