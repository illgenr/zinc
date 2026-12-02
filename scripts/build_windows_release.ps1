# Configures, builds and deploys a Windows (MinGW) release build into build/build-release/bin.
# With -Installer, also packages it into install/wininstaller/Zinc-v<version>.exe.
# Usage: powershell -ExecutionPolicy Bypass -File scripts/build_windows_release.ps1 [-Installer] [-Run]
# Qt, MinGW, optional ICU, CMake, Ninja and the Installer Framework are found on any drive
# (see scripts/windows_toolchain.ps1); pass -QtDir, -MingwDir, -IcuRoot or -IfwDir to override.
param(
    [string]$QtDir = "",
    [string]$MingwDir = "",
    [string]$IcuRoot = "",
    [string]$IfwDir = "",
    [string]$BuildDir = "",
    [switch]$Installer,
    [switch]$Run
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "windows_toolchain.ps1")
if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot "build/build-release"
}

$toolchain = Resolve-ZincWindowsToolchain -QtDir $QtDir -MingwDir $MingwDir -IcuRoot $IcuRoot -IfwDir $IfwDir
$zincExe = Invoke-ZincWindowsBuild -Toolchain $toolchain -RepoRoot $repoRoot -BuildDir $BuildDir -Config Release

Write-Host "Release build ready: $zincExe"

if ($Installer) {
    # Same packaging as scripts/build_windows_installer.ps1.
    $installerExe = New-ZincWindowsInstaller -RepoRoot $repoRoot -BuildDir $BuildDir -IfwDir $toolchain.IfwDir
    Write-Host "Installer ready: $installerExe"
}

if ($Run) {
    & $zincExe
}
