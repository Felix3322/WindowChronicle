# Window Chronicle Lite Native

The Lite edition is a native Win32 C++ application. It does not use .NET, WinUI, the
Windows App Runtime, or the Visual C++ runtime DLLs.

## Build

Run `build.ps1` from PowerShell. The script uses Visual Studio 2022 Build Tools,
targets x86 for wider Windows compatibility, and links the C/C++ runtime statically
(`/MT`). The resulting single executable is written to `publish`.

## System requirements

- Windows 7 SP1 or later
- No .NET installation required
- No VC++ Redistributable required

## Interface structure

- `Theme.h` / `Theme.cpp` — Fluent colour tokens, system accent and light/dark
  detection, per-monitor DPI scaling, anti-aliased GDI+ drawing primitives, and the
  vector glyphs. Nothing depends on Segoe Fluent Icons, so Windows 7 renders the same.
- `Strings.h` / `Strings.cpp` — the string table. Adding a language means adding one
  column there.
- `Ui.cpp` — the main window; `Preview.cpp` — the record browser. Both are owner-drawn
  and share one palette.

## Recorded data

Each snapshot contains a full-desktop JPEG, per-window JPEGs, `windows.txt`, and
`snapshot.json`. Window title, process ID/name/command line, bounds, window class, and
Explorer tab paths are included when Windows permits access.

The preview is a structured record browser: choose a snapshot and then select the full
desktop or an individual window to view its image and metadata.

## Behaviour

- Closing the window hides it to the notification area and recording continues; the
  tray menu offers capture, pause and exit. Turn the switch off to make the close
  button exit instead.
- The interface follows the system light/dark theme and accent colour, and updates
  live when either changes.
- The interface language follows the system by default and can be switched to English
  or 简体中文 at any time without a restart.

The normal data root is `%LOCALAPPDATA%\WindowChronicleLite\Records`. The executable is
portable: it runs from its current path and never copies or relaunches itself. If login
startup is enabled, the Run entry points directly to that current path.
