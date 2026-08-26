param(
    [Parameter(Mandatory = $true)]
    [string]$Executable
)

$ErrorActionPreference = 'Stop'

$resolvedExecutable = (Resolve-Path -LiteralPath $Executable).Path
$probeRoot = Join-Path (Split-Path -Parent $PSScriptRoot) 'standalone-exe-probe'
if (Test-Path -LiteralPath $probeRoot) {
    [System.IO.Directory]::Delete($probeRoot, $true)
}
New-Item -ItemType Directory -Path $probeRoot | Out-Null

$isolatedExecutable = Join-Path $probeRoot 'WindowChronicle.exe'
$uiResult = Join-Path $probeRoot 'ui-result'
New-Item -ItemType Directory -Path $uiResult | Out-Null
Copy-Item -LiteralPath $resolvedExecutable -Destination $isolatedExecutable

$stdout = Join-Path $probeRoot 'stdout.txt'
$stderr = Join-Path $probeRoot 'stderr.txt'
$process = Start-Process -FilePath $isolatedExecutable `
    -ArgumentList @('--ui-smoke', $uiResult) `
    -WorkingDirectory $probeRoot `
    -WindowStyle Hidden `
    -Environment @{
        DOTNET_DISABLE_GUI_ERRORS = '1'
        DOTNET_ROOT = 'C:\__windowchronicle_no_dotnet__'
        DOTNET_ROOT_X64 = 'C:\__windowchronicle_no_dotnet__'
        DOTNET_MULTILEVEL_LOOKUP = '0'
    } `
    -RedirectStandardOutput $stdout `
    -RedirectStandardError $stderr `
    -PassThru

if (-not $process.WaitForExit(60000)) {
    $process.Kill($true)
    throw 'Standalone EXE probe timed out.'
}

$marker = Join-Path $uiResult 'ui-smoke-ok.txt'
if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $marker)) {
    $errorText = if (Test-Path -LiteralPath $stderr) { Get-Content -LiteralPath $stderr -Raw } else { '' }
    throw "Standalone EXE failed. ExitCode=$($process.ExitCode) Error=$errorText"
}

[pscustomobject]@{
    Passed = $true
    ExitCode = $process.ExitCode
    ExecutableBytes = (Get-Item -LiteralPath $isolatedExecutable).Length
    Marker = $marker
}
