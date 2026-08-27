# Window Chronicle / 窗口足迹

<p align="center">
  <img src="https://github.com/user-attachments/assets/03211055-6b52-42bc-a53c-965e7fdf04ff" width="49%" />
  <img src="https://github.com/user-attachments/assets/eef0386c-f91b-42f6-ab12-121184f96f17" width="49%" />
</p>

<p align="center">
  <img src="https://github.com/user-attachments/assets/602f05dd-eb52-42fb-9261-46c0ad35c00b" width="49%" />
  <img src="https://github.com/user-attachments/assets/e00168f7-8a11-4a55-af9a-1ba5e802af98" width="49%" />
</p>

## 防止在意外关机后丢失所有工作数据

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
