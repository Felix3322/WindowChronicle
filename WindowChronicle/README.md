# Window Chronicle (WinUI)

The WinUI 3 edition. It captures once at startup and then every 5 minutes by default;
the interval is configurable from 1 to 1440 minutes in the interface.

Each record contains:

- a full virtual-desktop screenshot;
- for every visible top-level window with a title: the title, process name, process
  command line, bounds and an individual screenshot;
- the path and selection state of every File Explorer tab;
- `windows.txt` plus a structured `snapshot.json`.

The interface also offers: capture now, pause, start at sign-in, retention in days,
close to the notification area, a language switch (English / 简体中文), the record
browser for any past snapshot, and the "block shutdown / restart / sign-out" switch.

## Running

Run `WindowChronicle.exe`. It is a self-contained x64 single file and does not read
or depend on a machine-wide .NET installation. On first run it copies itself to:

```text
%LOCALAPPDATA%\WindowChronicle\App\WindowChronicle.exe
```

Records are written to:

```text
%LOCALAPPDATA%\WindowChronicle\Records\yyyy-MM-dd\yyyyMMdd-HHmmss-fff\
```

Each record directory contains:

```text
desktop-full.jpg
windows.txt
snapshot.json
windows\window_*.jpg
```

If the previous run did not exit cleanly, the next launch opens the record browser in
recovery mode on the most recent snapshot. Otherwise "Browse records" opens it on any
snapshot you pick.

## Interface structure

- `MainWindow.xaml` / `PreviewWindow.xaml` hold the entire layout; the code-behind only
  handles window chrome, the notification area, and forwarding events.
- `Themes/Tokens.xaml` holds the design tokens. Colours reference the built-in Fluent
  theme brushes, so light, dark and high-contrast need no extra branches.
- `ViewModels/` holds the observable state; `Localization/LocalizedStrings.cs` holds the
  string table. Adding a language means adding one column there.

## Settings notes

- A retention of `0` keeps records forever; above `0`, day folders older than the
  window are deleted after each successful capture.
- "Close to the notification area" is on by default: closing the window hides it and
  recording continues. Turn it off to make the close button exit the app.
- "Block shutdown / restart / sign-out" is off by default. When on, the app refuses
  ordinary Windows end-session requests and registers a visible block reason. A user's
  forced shutdown, a critical system shutdown, power loss and bug checks cannot be
  blocked by an application.
- Below 512 MB of free disk space, titles, command lines and paths are still recorded
  but screenshots are skipped.
- Some protected processes may report an empty command line; the secure desktop,
  DRM-protected content and certain minimized windows may not be capturable. The
  outcome is recorded in `snapshot.json`.

## Compatibility

- Windows x64, minimum target Windows 10 2004 (19041).
- Multi-tab Explorer recording needs the tabbed File Explorer in Windows 11; older
  Explorer versions record one path per window.
- .NET 8 and Windows App SDK 2.4 are embedded in the EXE.

For older systems use `WindowChronicleLite.exe`, which is pure native C++/Win32 and
needs no .NET, WinUI, Windows App Runtime or VC++ Redistributable.

## Building

With the .NET 8 SDK installed:

```powershell
.\build.ps1
```

`Test-StandaloneExe.ps1` copies the built executable to an empty directory outside the
project, points `DOTNET_ROOT` at a path that does not exist, and launches the interface.
It exists to catch a reintroduced framework dependency.
