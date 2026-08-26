# Window Chronicle / 窗口足迹

Windows 工作现场定时记录器。默认每 5 分钟在本机保存一次完整桌面、可见窗口、窗口标题与进程命令行，并记录文件资源管理器每个 Tab 的路径。

## 功能

- 完整虚拟桌面截图与每个可见窗口的独立截图
- 窗口标题、进程名、PID、命令行、窗口类和位置
- 文件资源管理器所有 Tab 的路径与选中状态
- 可调整记录频率与历史保留天数
- 任意历史记录的结构化预览
- 登录后自动启动
- 上次异常退出时立即显示恢复预览
- 可选阻止关机、重启和注销

## 两个版本

| 版本 | 技术 | 系统要求 | 运行时 |
| --- | --- | --- | --- |
| Window Chronicle | C# / WinUI 3 | Windows 10 2004 x64 或更高 | 自包含单文件，内嵌 .NET 与 Windows App SDK |
| Window Chronicle Lite | C++ / Win32 x86 | Windows 7 SP1 或更高 | 不需要 .NET、WinUI、Windows App Runtime 或 VC++ Redistributable |

可执行文件见 [Releases](https://github.com/Felix3322/WindowChronicle/releases/latest)。

## 数据位置

所有记录仅保存在本机：

- WinUI：`%LOCALAPPDATA%\WindowChronicle\Records`
- Lite：`%LOCALAPPDATA%\WindowChronicleLite\Records`

每次记录包含 `desktop-full.jpg`、`snapshot.json`、`windows.txt` 和 `windows\window_*.jpg`。

## 构建

WinUI 版本需要 .NET 8 SDK：

```powershell
cd WindowChronicle
.\build.ps1
```

Lite 版本需要 Visual Studio 2022 C++ Build Tools：

```powershell
cd WindowChronicleLiteNative
.\build.ps1
```

## 注意

“阻止关机、重启和注销”只能拒绝普通的 Windows 会话结束请求，无法阻止强制关机、断电、蓝屏或系统关键关机。部分受保护进程的命令行、DRM 内容和安全桌面可能无法读取或截图。

## License

[MIT](LICENSE)
