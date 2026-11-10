# Configures, builds and deploys a Windows (MinGW) release build into build/build-release/bin.
# With -Installer, also packages it into install/wininstaller/Zinc-v<version>.exe.
# Usage: powershell -ExecutionPolicy Bypass -File scripts/build_windows_release.ps1 [-Installer] [-Run]
# Qt, MinGW, ICU, CMake, Ninja and the Installer Framework are found on any drive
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
    $IfwDir = $toolchain.IfwDir
    if (-not $IfwDir) {
        throw "Qt Installer Framework not found under <QtRoot>\Tools\QtInstallerFramework. Pass -IfwDir."
    }
    $installerDir = Join-Path $repoRoot "install/wininstaller"
    $packageDir = Join-Path $installerDir "packages/Zinc"
    $version = [regex]::Match(
        (Get-Content (Join-Path $repoRoot "CMakeLists.txt") -Raw),
        'project\(zinc VERSION ([0-9.]+)'
    ).Groups[1].Value
    if (-not $version) {
        throw "Could not read the project version from CMakeLists.txt."
    }

    # robocopy exit codes below 8 mean success.
    & robocopy (Join-Path $BuildDir "bin") (Join-Path $packageDir "data") /MIR /NFL /NDL /NJH /NJS /NP
    if ($LASTEXITCODE -ge 8) {
        throw "robocopy failed with exit code $LASTEXITCODE."
    }
    $global:LASTEXITCODE = 0

    Copy-Item (Join-Path $repoRoot "LICENSES/GPL-3.0.txt") (Join-Path $packageDir "meta/GPL-3.0.txt") -Force

    $installerExe = Join-Path $installerDir "Zinc-v$version.exe"
    Invoke-ZincNative "$IfwDir/bin/binarycreator.exe" @(
        "--offline-only",
        "-c", (Join-Path $installerDir "config/config.xml"),
        "-t", "$IfwDir/bin/installerbase.exe",
        "-p", (Join-Path $installerDir "packages"),
        $installerExe
    )

    Write-Host "Installer ready: $installerExe"
}

if ($Run) {
    & $zincExe
}
