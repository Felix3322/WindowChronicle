# Window Chronicle Lite Native

The Lite edition is a native Win32 C++ application. It does not use .NET,
WinUI, Windows App Runtime, or the Visual C++ runtime DLLs.

## Build

Run `build.ps1` from PowerShell. The script uses Visual Studio 2022 Build Tools,
targets x86 for wider Windows compatibility, and links the C/C++ runtime
statically (`/MT`). The resulting single executable is written to `publish`.

## System requirements

- Windows 7 SP1 or later
- No .NET installation required
- No VC++ Redistributable required

## Recorded data

Each snapshot contains a full-desktop JPEG, per-window JPEGs, `windows.txt`,
and `snapshot.json`. Window title, process ID/name/command line, bounds, window
class, and Explorer tab paths are included when Windows permits access.

The preview is a structured record browser: choose a snapshot and then select
the full desktop or an individual window to view its image and metadata.

The normal data root is `%LOCALAPPDATA%\WindowChronicleLite\Records`.
The executable is portable: it runs from its current path and never copies or
relaunches itself. If login startup is enabled, the Run entry points directly
to that current path.
