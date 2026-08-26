param(
    [string]$OutputDirectory = (Join-Path $PSScriptRoot 'publish')
)

$ErrorActionPreference = 'Stop'

dotnet publish (Join-Path $PSScriptRoot 'WindowChronicle.csproj') `
    -c Release `
    -r win-x64 `
    --self-contained true `
    -p:Platform=x64 `
    -o $OutputDirectory

Write-Host "Published to $OutputDirectory"
