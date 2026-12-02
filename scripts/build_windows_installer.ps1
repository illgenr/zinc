# Builds the Windows (Qt Installer Framework) installer install/wininstaller/Zinc-v<version>.exe.
# By default it first runs a fresh release build and deploy into build/build-release/bin
# (as scripts/build_windows_release.ps1 does); -SkipBuild packages the existing bin/ as is.
# Usage: powershell -ExecutionPolicy Bypass -File scripts/build_windows_installer.ps1 [-SkipBuild] [-Run]
# Qt, MinGW, optional ICU, CMake, Ninja and the Installer Framework are found on any drive
# (see scripts/windows_toolchain.ps1); pass -QtDir, -MingwDir, -IcuRoot or -IfwDir to override.
# The version comes from CMakeLists.txt (scripts/update_version.sh); upload the result
# with scripts/upload_release.ps1 -Installer.
param(
    [string]$QtDir = "",
    [string]$MingwDir = "",
    [string]$IcuRoot = "",
    [string]$IfwDir = "",
    [string]$BuildDir = "",
    [switch]$SkipBuild,
    [switch]$Run
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "windows_toolchain.ps1")
if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot "build/build-release"
}

if ($SkipBuild) {
    # Packaging needs only the Installer Framework, not the whole toolchain.
    if (-not $IfwDir) {
        $qtRoots = if ($QtDir) { @(Get-ZincQtRootFromKit $QtDir) } else { @(Get-ZincDriveRoots) | ForEach-Object { Join-Path $_ "Qt" } }
        $IfwDir = Select-ZincFirst ($qtRoots | ForEach-Object { Find-ZincIfwDir -QtRoot $_ } | Where-Object { $_ })
    }
} else {
    $toolchain = Resolve-ZincWindowsToolchain -QtDir $QtDir -MingwDir $MingwDir -IcuRoot $IcuRoot -IfwDir $IfwDir
    $IfwDir = $toolchain.IfwDir
    $zincExe = Invoke-ZincWindowsBuild -Toolchain $toolchain -RepoRoot $repoRoot -BuildDir $BuildDir -Config Release
    Write-Host "Release build ready: $zincExe"
}

$installerExe = New-ZincWindowsInstaller -RepoRoot $repoRoot -BuildDir $BuildDir -IfwDir $IfwDir
Write-Host "Installer ready: $installerExe"

if ($Run) {
    & $installerExe
}
