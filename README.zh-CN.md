# 窗口足迹 / Window Chronicle

[English](README.md) · **简体中文**

<p align="center">
  <img src="https://github.com/user-attachments/assets/03211055-6b52-42bc-a53c-965e7fdf04ff" width="49%" />
  <img src="https://github.com/user-attachments/assets/eef0386c-f91b-42f6-ab12-121184f96f17" width="49%" />
</p>

<p align="center">
  <img src="https://github.com/user-attachments/assets/602f05dd-eb52-42fb-9261-46c0ad35c00b" width="49%" />
  <img src="https://github.com/user-attachments/assets/e00168f7-8a11-4a55-af9a-1ba5e802af98" width="49%" />
</p>

## 防止在意外关机后丢失所有工作数据

窗口足迹会定时记录你当时开着什么：每个可见窗口、它的进程与命令行、位置尺寸、
逐窗口截图、一张全桌面截图，以及每个文件资源管理器标签背后的路径。崩溃或被强制
重启之后，它会把最后保存下来的那一份工作现场摆到你面前，照着恢复即可。

| 版本 | 技术 | 系统要求 | 运行时 |
| --- | --- | --- | --- |
| Window Chronicle | C# / WinUI 3 | Windows 10 2004 x64 或更高 | 自包含单文件，内嵌 .NET 与 Windows App SDK |
| Window Chronicle Lite | C++ / Win32 x86 | Windows 7 SP1 或更高 | 不需要 .NET、WinUI、Windows App Runtime 或 VC++ Redistributable |

可执行文件见 [Releases](https://github.com/Felix3322/WindowChronicle/releases/latest)。

## 功能

- **定时记录** —— 间隔可调，从 1 分钟到 24 小时。
- **记录浏览器** —— 选一条记录、选一个窗口，左右对照着看截图和结构化元数据。
- **异常恢复** —— 上次没有正常退出的话，下次启动会自动打开最后保存的工作现场。
- **关闭到托盘** —— 关掉窗口只是收进通知区域，记录照常进行。右键托盘图标可以
  立即记录、暂停或退出。
- **中英双语** —— 默认跟随系统语言，随时可切换，不需要重启。
- **跟随系统主题** —— 亮色与暗色，并使用你的 Windows 强调色。
- **自动清理** —— 按设定的保留天数删除过期记录。
- **登录后自启动** —— 开机登录后就在后台继续记录。

## 数据位置

所有记录仅保存在本机，不会上传到任何地方。

- WinUI 版：`%LOCALAPPDATA%\WindowChronicle\Records`
- Lite 版：`%LOCALAPPDATA%\WindowChronicleLite\Records`

每次记录是一个目录，包含 `desktop-full.jpg`、`snapshot.json`、`windows.txt`
和 `windows\window_*.jpg`。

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

“阻止关机、重启和注销”只能拒绝普通的 Windows 会话结束请求，无法阻止强制关机、
断电、蓝屏或系统关键关机。部分受保护进程的命令行、DRM 内容和安全桌面可能无法
读取或截图。

## License

[MIT](LICENSE)
