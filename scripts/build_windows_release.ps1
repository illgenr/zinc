# Configures, builds and deploys a Windows (MinGW) release build into build/build-release/bin.
# With -Installer, also packages it into install/wininstaller/Zinc-v<version>.exe.
# Usage: powershell -ExecutionPolicy Bypass -File scripts/build_windows_release.ps1 [-Installer] [-Run]
param(
    [string]$QtDir = "C:/Qt/6.10.1/mingw_64",
    [string]$MingwDir = "C:/Qt/Tools/mingw1310_64",
    [string]$IcuRoot = "C:/code/icu-mingw64",
    [string]$IfwDir = "C:/Qt/Tools/QtInstallerFramework/4.10",
    [string]$BuildDir = "",
    [switch]$Installer,
    [switch]$Run
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot "build/build-release"
}

# Native commands don't throw on failure, so check the exit code of each one.
function Invoke-Native {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Exe,

        [string[]]$Arguments = @()
    )

    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE."
    }
}

$env:Path = "$MingwDir/bin;" + $env:Path

Invoke-Native "cmake" @(
    "-S", $repoRoot,
    "-B", $BuildDir,
    "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=Release",
    "-DCMAKE_PREFIX_PATH=$QtDir/bin",
    "-DQt6_DIR=$QtDir/lib/cmake/Qt6",
    "-DZINC_BUILD_TESTS=OFF",
    "-DICU_ROOT=$IcuRoot",
    "-DQT_QMAKE_EXECUTABLE:FILEPATH=$QtDir/bin/qmake.exe",
    "-DCMAKE_C_COMPILER:FILEPATH=$MingwDir/bin/gcc.exe",
    "-DCMAKE_CXX_COMPILER:FILEPATH=$MingwDir/bin/g++.exe"
)

Invoke-Native "ninja" @("-C", $BuildDir)

$zincExe = Join-Path $BuildDir "bin/zinc.exe"
Invoke-Native "$QtDir/bin/windeployqt.exe" @(
    "--release",
    "--no-translations",
    "--qmldir=$(Join-Path $repoRoot 'qml')",
    $zincExe
)

Write-Host "Release build ready: $zincExe"

if ($Installer) {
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
    Invoke-Native "$IfwDir/bin/binarycreator.exe" @(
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
