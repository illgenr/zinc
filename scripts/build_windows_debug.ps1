# Configures, builds and deploys a Windows (MinGW) debug build into build/build-debug/bin.
# Usage: powershell -ExecutionPolicy Bypass -File scripts/build_windows_debug.ps1 [-Run]
# Qt, MinGW, optional ICU, CMake and Ninja are found on any drive (see scripts/windows_toolchain.ps1);
# pass -QtDir, -MingwDir or -IcuRoot to override.
param(
    [string]$QtDir = "",
    [string]$MingwDir = "",
    [string]$IcuRoot = "",
    [string]$BuildDir = "",
    [switch]$Run
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "windows_toolchain.ps1")
if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot "build/build-debug"
}

$toolchain = Resolve-ZincWindowsToolchain -QtDir $QtDir -MingwDir $MingwDir -IcuRoot $IcuRoot
$zincExe = Invoke-ZincWindowsBuild -Toolchain $toolchain -RepoRoot $repoRoot -BuildDir $BuildDir -Config Debug

Write-Host "Debug build ready: $zincExe"

if ($Run) {
    & $zincExe
}
