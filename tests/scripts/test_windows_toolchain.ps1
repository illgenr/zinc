# Self-test for scripts/windows_toolchain.ps1: builds fake Qt / MinGW / ICU
# trees in a temporary directory and checks what the discovery functions pick.
# Usage: powershell -ExecutionPolicy Bypass -File tests/scripts/test_windows_toolchain.ps1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
. (Join-Path $repoRoot "scripts/windows_toolchain.ps1")

$script:failures = 0
function Assert-Equal([string]$Name, $Actual, $Expected) {
    if ("$Actual" -ne "$Expected") {
        Write-Host "FAIL: $Name`n  expected: '$Expected'`n  actual:   '$Actual'"
        $script:failures++
    } else {
        Write-Host "ok: $Name"
    }
}

function New-FakeFile([string]$Path) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    Set-Content -LiteralPath $Path -Value "" -Encoding ascii
}

function New-FakeIcu([string]$Prefix, [switch]$Msvc) {
    New-FakeFile (Join-Path $Prefix "include/unicode/uvernum.h")
    New-FakeFile (Join-Path $Prefix "bin/icuuc77.dll")
    New-FakeFile (Join-Path $Prefix "bin/icudt77.dll")
    if ($Msvc) {
        New-FakeFile (Join-Path $Prefix "lib/icuuc.lib")
    } else {
        New-FakeFile (Join-Path $Prefix "lib/libicuuc.dll.a")
    }
}

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("zinc-toolchain-test-" + [guid]::NewGuid())
$driveA = Join-Path $tmp "A"
$driveB = Join-Path $tmp "B"
$qtRoot = Join-Path $driveA "Qt"

try {
    # Qt kits: 6.10.10 must beat 6.10.3 and 6.9.0 (numeric, not text, order).
    # 6.11.0 has no MinGW kit and 7.0.0 is not Qt 6, so both are skipped.
    foreach ($v in "6.9.0", "6.10.3", "6.10.10") {
        New-FakeFile (Join-Path $qtRoot "$v/mingw_64/bin/qmake.exe")
    }
    New-FakeFile (Join-Path $qtRoot "6.11.0/llvm-mingw_64/bin/qmake.exe")
    New-FakeFile (Join-Path $qtRoot "7.0.0/mingw_64/bin/qmake.exe")
    New-Item -ItemType Directory -Force -Path (Join-Path $qtRoot "Docs") | Out-Null

    # Compilers: mingw1310 beats mingw1120; llvm-mingw is not a match.
    New-FakeFile (Join-Path $qtRoot "Tools/mingw1120_64/bin/g++.exe")
    New-FakeFile (Join-Path $qtRoot "Tools/mingw1310_64/bin/g++.exe")
    New-FakeFile (Join-Path $qtRoot "Tools/llvm-mingw1706_64/bin/g++.exe")

    New-FakeFile (Join-Path $qtRoot "Tools/CMake_64/bin/cmake.exe")
    New-FakeFile (Join-Path $qtRoot "Tools/Ninja/ninja.exe")
    New-FakeFile (Join-Path $qtRoot "Tools/QtInstallerFramework/4.8/bin/binarycreator.exe")
    New-FakeFile (Join-Path $qtRoot "Tools/QtInstallerFramework/4.10/bin/binarycreator.exe")

    # ICU: drive A only has an MSVC build, drive B has the MinGW build.
    New-FakeIcu (Join-Path $driveA "code/icu-mingw64") -Msvc
    New-FakeIcu (Join-Path $driveB "code/icu-mingw64")

    $kit = Join-Path $qtRoot "6.10.10/mingw_64"
    Assert-Equal "newest Qt 6 MinGW kit" (Find-ZincQtDir -QtRoots @((Join-Path $tmp "missing"), $qtRoot)) $kit
    Assert-Equal "no Qt kit" (Find-ZincQtDir -QtRoots @((Join-Path $tmp "missing"))) ""
    Assert-Equal "Qt root from kit" (Get-ZincQtRootFromKit $kit) $qtRoot

    Assert-Equal "newest MinGW" (Find-ZincMingwDir -QtRoot $qtRoot) (Join-Path $qtRoot "Tools/mingw1310_64")
    Assert-Equal "newest IFW" (Find-ZincIfwDir -QtRoot $qtRoot) (Join-Path $qtRoot "Tools/QtInstallerFramework/4.10")

    Assert-Equal "ICU candidates" ((Get-ZincIcuCandidates -DriveRoots @("C:\", "F:\")) -join ";") `
        "C:\code\icu-mingw64;C:\icu-mingw64;F:\code\icu-mingw64;F:\icu-mingw64"
    Assert-Equal "MinGW ICU skips MSVC build" `
        (Find-ZincIcuRoot -Candidates (Get-ZincIcuCandidates -DriveRoots @($driveA, $driveB))) `
        (Join-Path $driveB "code/icu-mingw64")
    Assert-Equal "no ICU" (Find-ZincIcuRoot -Candidates @((Join-Path $tmp "missing"))) ""

    Assert-Equal "Qt's CMake preferred" (Find-ZincTool -Name "cmake" -Preferred @((Join-Path $qtRoot "Tools/CMake_64/bin/cmake.exe"))) `
        (Join-Path $qtRoot "Tools/CMake_64/bin/cmake.exe")
    Assert-Equal "missing tool" (Find-ZincTool -Name "zinc-no-such-tool" -Preferred @((Join-Path $tmp "nope.exe"))) ""

    # Resolve: explicit values are kept, blanks are discovered.
    $tc = Resolve-ZincWindowsToolchain -QtRoots @($qtRoot) -DriveRoots @($driveA, $driveB)
    Assert-Equal "resolve Qt" $tc.QtDir $kit
    Assert-Equal "resolve MinGW" $tc.MingwDir (Join-Path $qtRoot "Tools/mingw1310_64")
    Assert-Equal "resolve ICU" $tc.IcuRoot (Join-Path $driveB "code/icu-mingw64")
    Assert-Equal "resolve CMake" $tc.CMake (Join-Path $qtRoot "Tools/CMake_64/bin/cmake.exe")
    Assert-Equal "resolve Ninja" $tc.Ninja (Join-Path $qtRoot "Tools/Ninja/ninja.exe")
    Assert-Equal "resolve IFW" $tc.IfwDir (Join-Path $qtRoot "Tools/QtInstallerFramework/4.10")

    $oldKit = Join-Path $qtRoot "6.9.0/mingw_64"
    $tc = Resolve-ZincWindowsToolchain -QtDir $oldKit -IcuRoot "X:/my-icu" -QtRoots @() -DriveRoots @()
    Assert-Equal "explicit Qt kept" $tc.QtDir $oldKit
    Assert-Equal "explicit ICU kept" $tc.IcuRoot "X:/my-icu"
    Assert-Equal "MinGW found from explicit Qt" $tc.MingwDir (Join-Path $qtRoot "Tools/mingw1310_64")

    # Missing ICU is optional (e.g. drive A has only an MSVC ICU build, not MinGW).
    $tcNoIcu = Resolve-ZincWindowsToolchain -QtRoots @($qtRoot) -DriveRoots @($driveA)
    Assert-Equal "missing ICU succeeds as empty" $tcNoIcu.IcuRoot ""

    $threw = $false
    try { Resolve-ZincWindowsToolchain -QtRoots @((Join-Path $tmp "missing")) -DriveRoots @() | Out-Null } catch { $threw = $true }
    Assert-Equal "missing Qt throws" $threw $true

    # Installer helpers.
    Assert-Equal "project version" (Get-ZincProjectVersion "project(zinc VERSION 2.1.3 LANGUAGES CXX)") "2.1.3"
    $threw = $false
    try { Get-ZincProjectVersion "project(other)" | Out-Null } catch { $threw = $true }
    Assert-Equal "missing project version throws" $threw $true

    $ifw = Join-Path $qtRoot "Tools/QtInstallerFramework/4.10"
    $installerDir = Join-Path $tmp "repo/install/wininstaller"
    $plan = Get-ZincInstallerPlan -RepoRoot (Join-Path $tmp "repo") -BuildDir (Join-Path $tmp "build") -IfwDir $ifw -Version "2.1.3"
    Assert-Equal "installer source" $plan.SourceDir (Join-Path $tmp "build/bin")
    Assert-Equal "installer payload" $plan.DataDir (Join-Path $installerDir "packages/Zinc/data")
    Assert-Equal "installer output" $plan.OutputExe (Join-Path $installerDir "Zinc-v2.1.3.exe")
    Assert-Equal "binarycreator" $plan.BinaryCreator (Join-Path $ifw "bin/binarycreator.exe")
    Assert-Equal "binarycreator arguments" ($plan.Arguments -join "|") (@(
        "--offline-only",
        "--compression", "5",
        "-c", (Join-Path $installerDir "config/config.xml"),
        "-t", (Join-Path $ifw "bin/installerbase.exe"),
        "-p", (Join-Path $installerDir "packages"),
        (Join-Path $installerDir "Zinc-v2.1.3.exe")
    ) -join "|")

    # Pruning unused windeployqt artifacts.
    $deployBin = Join-Path $tmp "deploy-bin"
    New-FakeFile (Join-Path $deployBin "sqldrivers/qsqlite.dll")
    New-FakeFile (Join-Path $deployBin "sqldrivers/qsqlodbc.dll")
    New-FakeFile (Join-Path $deployBin "sqldrivers/qsqlpsql.dll")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/Controls.qmltypes")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/Fusion/Button.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/Material/Material.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/FluentWinUI3/Button.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/Imagine/Button.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/Universal/Button.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Controls/designer/Control.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Effects/Effects.qml")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/LocalStorage/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Particles/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Shapes/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/Timeline/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/VectorImage/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQuick/tooling/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtNetwork/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQml/XmlListModel/qmldir")
    New-FakeFile (Join-Path $deployBin "qml/QtQml/qmldir")
    Remove-ZincUnusedWindowsDeployFiles $deployBin
    Assert-Equal "SQLite driver kept" (Test-Path (Join-Path $deployBin "sqldrivers/qsqlite.dll")) $true
    Assert-Equal "ODBC driver removed" (Test-Path (Join-Path $deployBin "sqldrivers/qsqlodbc.dll")) $false
    Assert-Equal "PostgreSQL driver removed" (Test-Path (Join-Path $deployBin "sqldrivers/qsqlpsql.dll")) $false
    Assert-Equal "qmltypes removed" (Test-Path (Join-Path $deployBin "qml/QtQuick/Controls/Controls.qmltypes")) $false
    Assert-Equal "Controls qmldir kept" (Test-Path (Join-Path $deployBin "qml/QtQuick/Controls/qmldir")) $true
    Assert-Equal "Fusion style kept" (Test-Path (Join-Path $deployBin "qml/QtQuick/Controls/Fusion/Button.qml")) $true
    Assert-Equal "QtQml qmldir kept" (Test-Path (Join-Path $deployBin "qml/QtQml/qmldir")) $true
    foreach ($removedRel in @(
        "qml/QtQuick/Controls/Material",
        "qml/QtQuick/Controls/FluentWinUI3",
        "qml/QtQuick/Controls/Imagine",
        "qml/QtQuick/Controls/Universal",
        "qml/QtQuick/Controls/designer",
        "qml/QtQuick/Effects",
        "qml/QtQuick/LocalStorage",
        "qml/QtQuick/Particles",
        "qml/QtQuick/Shapes",
        "qml/QtQuick/Timeline",
        "qml/QtQuick/VectorImage",
        "qml/QtQuick/tooling",
        "qml/QtNetwork",
        "qml/QtQml/XmlListModel"
    )) {
        Assert-Equal "unused QML dir removed: $removedRel" (Test-Path (Join-Path $deployBin $removedRel)) $false
    }

    # The payload mirrors bin/ (stale files removed) and gets the license.
    Assert-Equal "shipped executables" ((Get-ZincShippedExecutables "C:\b\bin") -join "|") (@(
        (Join-Path "C:\b\bin" "zinc.exe"),
        (Join-Path "C:\b\bin" "zinc-extension-host.exe"),
        (Join-Path "C:\b\bin" "zinc-extension-host-gambit.exe")
    ) -join "|")
    Assert-Equal "shipped executables without Gambit" ((Get-ZincShippedExecutables "C:\b\bin" $false) -join "|") (@(
        (Join-Path "C:\b\bin" "zinc.exe"),
        (Join-Path "C:\b\bin" "zinc-extension-host.exe")
    ) -join "|")
    $savedGambit = $env:ZINC_PACKAGE_GAMBIT
    $env:ZINC_PACKAGE_GAMBIT = "OFF"
    Assert-Equal "opt-out drops the Gambit helper" (Get-ZincShippedExecutables "C:\b\bin").Count 2
    $env:ZINC_PACKAGE_GAMBIT = "maybe"
    $threw = $false
    try { Test-ZincPackageGambit | Out-Null } catch { $threw = $true }
    Assert-Equal "bad ZINC_PACKAGE_GAMBIT throws" $threw $true
    $env:ZINC_PACKAGE_GAMBIT = $savedGambit

    New-FakeFile (Join-Path $plan.SourceDir "zinc.exe")
    $threw = $false
    try { Copy-ZincInstallerPayload -Plan $plan } catch { $threw = $true }
    Assert-Equal "missing extension helper throws" $threw $true
    New-FakeFile (Join-Path $plan.SourceDir "zinc-extension-host.exe")
    $threw = $false
    try { Copy-ZincInstallerPayload -Plan $plan } catch { $threw = $true }
    Assert-Equal "missing Gambit helper throws" $threw $true
    New-FakeFile (Join-Path $plan.SourceDir "zinc-extension-host-gambit.exe")
    $threw = $false
    try { Copy-ZincInstallerPayload -Plan $plan } catch { $threw = $true }
    Assert-Equal "missing Gambit library sources throw" $threw $true
    New-FakeFile (Join-Path $plan.SourceDir "gambit/lib/srfi/1/1.sld")
    $threw = $false
    try { Copy-ZincInstallerPayload -Plan $plan } catch { $threw = $true }
    Assert-Equal "missing Gambit interpreter throws" $threw $true
    New-FakeFile (Join-Path $plan.SourceDir "gambit/bin/gsi.exe")
    New-FakeFile (Join-Path $plan.SourceDir "platforms/qwindows.dll")
    New-FakeFile (Join-Path $plan.DataDir "stale.dll")
    New-FakeFile (Join-Path $tmp "repo/LICENSES/GPL-3.0.txt")
    Copy-ZincInstallerPayload -Plan $plan
    Assert-Equal "payload has zinc.exe" (Test-Path (Join-Path $plan.DataDir "zinc.exe")) $true
    Assert-Equal "payload has the extension helper" (Test-Path (Join-Path $plan.DataDir "zinc-extension-host.exe")) $true
    Assert-Equal "payload has the Gambit helper" (Test-Path (Join-Path $plan.DataDir "zinc-extension-host-gambit.exe")) $true
    Assert-Equal "payload has the Gambit library sources" (Test-Path (Join-Path $plan.DataDir "gambit/lib/srfi/1/1.sld")) $true
    Assert-Equal "payload has the Gambit interpreter" (Test-Path (Join-Path $plan.DataDir "gambit/bin/gsi.exe")) $true
    Assert-Equal "payload has plugins" (Test-Path (Join-Path $plan.DataDir "platforms/qwindows.dll")) $true
    Assert-Equal "payload drops stale files" (Test-Path (Join-Path $plan.DataDir "stale.dll")) $false
    Assert-Equal "license copied" (Test-Path $plan.LicenseTarget) $true

    $threw = $false
    $emptyPlan = Get-ZincInstallerPlan -RepoRoot (Join-Path $tmp "repo") -BuildDir (Join-Path $tmp "no-build") -IfwDir $ifw -Version "2.1.3"
    try { Copy-ZincInstallerPayload -Plan $emptyPlan } catch { $threw = $true }
    Assert-Equal "missing zinc.exe throws" $threw $true
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

if ($script:failures -gt 0) {
    Write-Host "$script:failures test(s) failed"
    exit 1
}
Write-Host "All windows_toolchain tests passed"
