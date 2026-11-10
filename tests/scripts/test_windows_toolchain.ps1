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

    $threw = $false
    try { Resolve-ZincWindowsToolchain -QtRoots @((Join-Path $tmp "missing")) -DriveRoots @() | Out-Null } catch { $threw = $true }
    Assert-Equal "missing Qt throws" $threw $true
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

if ($script:failures -gt 0) {
    Write-Host "$script:failures test(s) failed"
    exit 1
}
Write-Host "All windows_toolchain tests passed"
