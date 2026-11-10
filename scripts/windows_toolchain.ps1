# Finds the Windows (MinGW) build toolchain on any drive. Dot-source this file.
# Each Find-* function returns "" when nothing matches; Resolve-ZincWindowsToolchain
# fills in whatever the caller left blank and throws when a required piece is missing.
#
# Looked for, on every filesystem drive <D>:
#   Qt kit    newest <D>:/Qt/6.x.y/mingw_64 (with bin/qmake.exe)
#   MinGW     newest <QtRoot>/Tools/mingw<N>_64 (with bin/g++.exe)
#   CMake     <QtRoot>/Tools/CMake_64/bin/cmake.exe, else cmake on PATH
#   Ninja     <QtRoot>/Tools/Ninja/ninja.exe, else ninja on PATH
#   ICU       <D>:/code/icu-mingw64 or <D>:/icu-mingw64 (a MinGW build: lib/libicuuc.dll.a)
#   IFW       newest <QtRoot>/Tools/QtInstallerFramework/<version>

function Get-ZincDriveRoots {
    @(Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue |
        Where-Object { $_.Root -and (Test-Path -LiteralPath $_.Root) } |
        ForEach-Object { $_.Root })
}

function ConvertTo-ZincVersion([string]$Text) {
    $version = $null
    if ([version]::TryParse($Text, [ref]$version)) { return $version }
    return $null
}

# Child directories of $Path whose names parse with $Parse, newest first.
function Get-ZincVersionedDirs([string]$Path, [scriptblock]$Parse) {
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) { return @() }
    @(Get-ChildItem -LiteralPath $Path -Directory |
        ForEach-Object {
            $version = & $Parse $_.Name
            if ($null -ne $version) { [pscustomobject]@{ Version = $version; Path = $_.FullName } }
        } |
        Sort-Object Version -Descending)
}

function Select-ZincFirst($Items) {
    $first = @($Items) | Select-Object -First 1
    if ($null -eq $first) { return "" }
    return [string]$first
}

function Find-ZincQtDir([string[]]$QtRoots) {
    $kits = foreach ($root in $QtRoots) {
        Get-ZincVersionedDirs $root { param($n) $v = ConvertTo-ZincVersion $n; if ($v -and $v.Major -eq 6) { $v } } |
            ForEach-Object { [pscustomobject]@{ Version = $_.Version; Path = Join-Path $_.Path "mingw_64" } } |
            Where-Object { Test-Path -LiteralPath (Join-Path $_.Path "bin/qmake.exe") }
    }
    Select-ZincFirst (@($kits) | Sort-Object Version -Descending | ForEach-Object { $_.Path })
}

# C:/Qt/6.10.3/mingw_64 -> C:/Qt
function Get-ZincQtRootFromKit([string]$QtDir) {
    Split-Path -Parent (Split-Path -Parent $QtDir)
}

function Find-ZincMingwDir([string]$QtRoot) {
    $dirs = Get-ZincVersionedDirs (Join-Path $QtRoot "Tools") { param($n) if ($n -match '^mingw(\d+)_64$') { [int]$Matches[1] } } |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.Path "bin/g++.exe") }
    Select-ZincFirst ($dirs | ForEach-Object { $_.Path })
}

function Find-ZincIfwDir([string]$QtRoot) {
    $dirs = Get-ZincVersionedDirs (Join-Path $QtRoot "Tools/QtInstallerFramework") { param($n) ConvertTo-ZincVersion $n } |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.Path "bin/binarycreator.exe") }
    Select-ZincFirst ($dirs | ForEach-Object { $_.Path })
}

function Get-ZincIcuCandidates([string[]]$DriveRoots) {
    foreach ($drive in $DriveRoots) {
        Join-Path $drive "code\icu-mingw64"
        Join-Path $drive "icu-mingw64"
    }
}

# Nuspell needs ICU's C++ API, so only a MinGW build (import library
# lib/libicuuc.dll.a plus runtime DLLs) is accepted.
function Test-ZincMingwIcuRoot([string]$Prefix) {
    (Test-Path -LiteralPath (Join-Path $Prefix "include/unicode/uvernum.h")) -and
    (Test-Path -LiteralPath (Join-Path $Prefix "lib/libicuuc.dll.a")) -and
    (@(Get-ChildItem -Path (Join-Path $Prefix "bin/icuuc*.dll") -ErrorAction SilentlyContinue).Count -gt 0)
}

function Find-ZincIcuRoot([string[]]$Candidates) {
    Select-ZincFirst (@($Candidates) | Where-Object { Test-ZincMingwIcuRoot $_ })
}

function Find-ZincTool([string]$Name, [string[]]$Preferred) {
    $found = @($Preferred) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) }
    $first = Select-ZincFirst $found
    if ($first) { return $first }
    $command = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    return ""
}

function Resolve-ZincWindowsToolchain {
    param(
        [string]$QtDir = "",
        [string]$MingwDir = "",
        [string]$IcuRoot = "",
        [string]$IfwDir = "",
        [string[]]$DriveRoots = (Get-ZincDriveRoots),
        [string[]]$QtRoots = (@(Get-ZincDriveRoots) | ForEach-Object { Join-Path $_ "Qt" })
    )

    if (-not $QtDir) { $QtDir = Find-ZincQtDir -QtRoots $QtRoots }
    if (-not $QtDir) {
        throw "No Qt 6 MinGW kit found (looked for <drive>:\Qt\6.*\mingw_64). Pass -QtDir."
    }
    $qtRoot = Get-ZincQtRootFromKit $QtDir

    if (-not $MingwDir) { $MingwDir = Find-ZincMingwDir -QtRoot $qtRoot }
    if (-not $MingwDir) {
        throw "No MinGW compiler found under $qtRoot\Tools (mingw*_64). Pass -MingwDir."
    }

    if (-not $IcuRoot) { $IcuRoot = Find-ZincIcuRoot -Candidates (Get-ZincIcuCandidates -DriveRoots $DriveRoots) }
    if (-not $IcuRoot) {
        throw "No MinGW ICU build found (looked for <drive>:\code\icu-mingw64 and <drive>:\icu-mingw64). Build it as described in AGENTS.md, or pass -IcuRoot."
    }

    if (-not $IfwDir) { $IfwDir = Find-ZincIfwDir -QtRoot $qtRoot }

    [pscustomobject]@{
        QtDir    = $QtDir
        MingwDir = $MingwDir
        IcuRoot  = $IcuRoot
        IfwDir   = $IfwDir
        # Qt's bundled CMake comes first: an older cmake on PATH may predate -S/-B.
        CMake    = Find-ZincTool -Name "cmake" -Preferred @((Join-Path $qtRoot "Tools/CMake_64/bin/cmake.exe"))
        Ninja    = Find-ZincTool -Name "ninja" -Preferred @((Join-Path $qtRoot "Tools/Ninja/ninja.exe"))
    }
}

# Native commands don't throw on failure, so check the exit code of each one.
function Invoke-ZincNative {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Exe,

        [string[]]$Arguments = @()
    )

    # Out-Host keeps tool output out of the caller's return value.
    & $Exe @Arguments | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE."
    }
}

# Configures, builds and windeployqt-deploys zinc.exe; returns its path.
function Invoke-ZincWindowsBuild {
    param(
        [Parameter(Mandatory = $true)] $Toolchain,
        [Parameter(Mandatory = $true)] [string]$RepoRoot,
        [Parameter(Mandatory = $true)] [string]$BuildDir,
        [ValidateSet("Debug", "Release")] [string]$Config = "Debug"
    )

    foreach ($tool in "CMake", "Ninja") {
        if (-not $Toolchain.$tool) { throw "$tool not found (install it with the Qt maintenance tool or put it on PATH)." }
    }
    Write-Host "Qt:    $($Toolchain.QtDir)"
    Write-Host "MinGW: $($Toolchain.MingwDir)"
    Write-Host "ICU:   $($Toolchain.IcuRoot)"
    Write-Host "CMake: $($Toolchain.CMake)"
    Write-Host "Ninja: $($Toolchain.Ninja)"

    # CMake wants forward slashes.
    $qtDir = $Toolchain.QtDir.Replace('\', '/')
    $mingwDir = $Toolchain.MingwDir.Replace('\', '/')
    $env:Path = "$($Toolchain.MingwDir)\bin;" + $env:Path

    Invoke-ZincNative $Toolchain.CMake @(
        "-S", $RepoRoot,
        "-B", $BuildDir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=$Config",
        "-DCMAKE_MAKE_PROGRAM:FILEPATH=$($Toolchain.Ninja.Replace('\', '/'))",
        "-DCMAKE_PREFIX_PATH=$qtDir",
        "-DQt6_DIR=$qtDir/lib/cmake/Qt6",
        "-DZINC_BUILD_TESTS=OFF",
        "-DICU_ROOT=$($Toolchain.IcuRoot.Replace('\', '/'))",
        "-DCMAKE_C_COMPILER:FILEPATH=$mingwDir/bin/gcc.exe",
        "-DCMAKE_CXX_COMPILER:FILEPATH=$mingwDir/bin/g++.exe"
    )

    Invoke-ZincNative $Toolchain.Ninja @("-C", $BuildDir)

    $zincExe = Join-Path $BuildDir "bin/zinc.exe"
    $deployArgs = @()
    if ($Config -eq "Release") { $deployArgs += "--release" }
    Invoke-ZincNative (Join-Path $Toolchain.QtDir "bin/windeployqt.exe") ($deployArgs + @(
        "--no-translations",
        "--qmldir=$(Join-Path $RepoRoot 'qml')",
        $zincExe
    ))
    return $zincExe
}
