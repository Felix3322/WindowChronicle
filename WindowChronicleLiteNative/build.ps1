param(
    [string]$OutputDirectory = (Join-Path $PSScriptRoot 'publish')
)

$ErrorActionPreference = 'Stop'
$vsDevCmd = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path -LiteralPath $vsDevCmd)) {
    throw "Visual Studio Build Tools not found: $vsDevCmd"
}

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$output = Join-Path (Resolve-Path -LiteralPath $OutputDirectory).Path 'WindowChronicleLite.exe'
$command = 'call "' + $vsDevCmd + '" -no_logo -arch=x86 -host_arch=x64 && rc /nologo resource.rc && cl /nologo /std:c++17 /O2 /MT /EHsc /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0601 Core.cpp Strings.cpp Theme.cpp Preview.cpp Ui.cpp resource.res /Fe:"' + $output + '" /link /SUBSYSTEM:WINDOWS,6.01 user32.lib gdi32.lib gdiplus.lib shell32.lib ole32.lib oleaut32.lib wbemuuid.lib uiautomationcore.lib comctl32.lib advapi32.lib shlwapi.lib'
& $env:SystemRoot\System32\cmd.exe /d /s /c $command
if ($LASTEXITCODE -ne 0) { throw "Native build failed with exit code $LASTEXITCODE" }

Write-Host "Published to $output"
