# Finds the Windows (MinGW) build toolchain on any drive. Dot-source this file.
# Each Find-* function returns "" when nothing matches; Resolve-ZincWindowsToolchain
# fills in whatever the caller left blank and throws when a required piece is missing.
#
# Looked for, on every filesystem drive <D>:
#   Qt kit    newest <D>:/Qt/6.x.y/mingw_64 (with bin/qmake.exe)
#   MinGW     newest <QtRoot>/Tools/mingw<N>_64 (with bin/g++.exe)
#   CMake     <QtRoot>/Tools/CMake_64/bin/cmake.exe, else cmake on PATH
#   Ninja     <QtRoot>/Tools/Ninja/ninja.exe, else ninja on PATH
#   ICU       <D>:/code/icu-mingw64 or <D>:/icu-mingw64 (optional; MinGW build: lib/libicuuc.dll.a)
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
    # Path.Combine, not Join-Path: Windows PowerShell's Join-Path throws for a
    # drive letter that does not exist.
    foreach ($drive in $DriveRoots) {
        [System.IO.Path]::Combine($drive, "code\icu-mingw64")
        [System.IO.Path]::Combine($drive, "icu-mingw64")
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

# True unless ZINC_PACKAGE_GAMBIT=OFF: Windows packages include the Gambit helper and its library
# sources (bin/gambit/lib), which a ZINC_GAMBIT_HELPER=ON build stages beside zinc.exe.
function Test-ZincPackageGambit {
    $value = $env:ZINC_PACKAGE_GAMBIT
    if ($value -and $value.ToUpperInvariant() -eq "OFF") { return $false }
    if ($value -and $value.ToUpperInvariant() -ne "ON") { throw "ZINC_PACKAGE_GAMBIT must be ON or OFF." }
    return $true
}

# Paths of the executables a Windows build ships in bin/: the app, the desktop extension
# helper (src/extensions/host_main.cpp) and, unless opted out, the Gambit helper, which need the
# same Qt and MinGW DLLs beside them. Pure.
function Get-ZincShippedExecutables([string]$BinDir, [bool]$Gambit = (Test-ZincPackageGambit)) {
    $names = @("zinc.exe", "zinc-extension-host.exe")
    if ($Gambit) { $names += "zinc-extension-host-gambit.exe" }
    return @($names | ForEach-Object { Join-Path $BinDir $_ })
}

# Throws unless every shipped executable (and, with Gambit, its library sources and gsi.exe) is in $BinDir.
function Assert-ZincShippedExecutables([string]$BinDir, [string]$Hint, [bool]$Gambit = (Test-ZincPackageGambit)) {
    foreach ($exe in Get-ZincShippedExecutables $BinDir $Gambit) {
        if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
            throw "No $(Split-Path -Leaf $exe) in $BinDir; $Hint"
        }
    }
    if ($Gambit) {
        $sld = Join-Path $BinDir "gambit/lib/srfi/1/1.sld"
        if (-not (Test-Path -LiteralPath $sld -PathType Leaf)) {
            throw "No Gambit library sources in $BinDir/gambit/lib (``import`` would fail); $Hint"
        }
        # Zinc's own Gambit interpreter, which language services run (ZINC_GAMBIT_GSI).
        $gsi = Join-Path $BinDir "gambit/bin/gsi.exe"
        if (-not (Test-Path -LiteralPath $gsi -PathType Leaf)) {
            throw "No Gambit interpreter in $BinDir/gambit/bin (language services need gsi.exe); $Hint"
        }
    }
}

# Strips debug symbols from shipped release executables, Gambit objects and DLLs using MinGW strip.exe.
function Invoke-ZincWindowsStrip {
    param(
        [Parameter(Mandatory = $true)] [string]$BinDir,
        [Parameter(Mandatory = $true)] [string]$MingwDir,
        [bool]$Gambit = (Test-ZincPackageGambit)
    )

    $stripExe = Join-Path $MingwDir "bin/strip.exe"
    if (-not (Test-Path -LiteralPath $stripExe -PathType Leaf)) { return }

    $targets = New-Object System.Collections.Generic.List[string]
    foreach ($exe in Get-ZincShippedExecutables $BinDir $Gambit) {
        if (Test-Path -LiteralPath $exe -PathType Leaf) { $targets.Add($exe) }
    }
    foreach ($dll in @(Get-ChildItem -LiteralPath $BinDir -Recurse -File -Filter "libgambit*.dll" -ErrorAction SilentlyContinue)) {
        $targets.Add($dll.FullName)
    }
    if ($Gambit) {
        $gsi = Join-Path $BinDir "gambit/bin/gsi.exe"
        if (Test-Path -LiteralPath $gsi -PathType Leaf) { $targets.Add($gsi) }
        $gambitLib = Join-Path $BinDir "gambit/lib"
        if (Test-Path -LiteralPath $gambitLib -PathType Container) {
            foreach ($obj in @(Get-ChildItem -LiteralPath $gambitLib -Recurse -File -Filter "*.o1" -ErrorAction SilentlyContinue)) {
                $targets.Add($obj.FullName)
            }
        }
    }

    # Batch arguments to stay well below Windows' CreateProcess command-line length limit.
    $batchSize = 50
    for ($i = 0; $i -lt $targets.Count; $i += $batchSize) {
        $end = [Math]::Min($i + $batchSize - 1, $targets.Count - 1)
        $batch = @($targets[$i..$end])
        Invoke-ZincNative $stripExe (@("--strip-unneeded") + $batch)
    }
}

# Prunes non-SQLite SQL drivers, QML type metadata (*.qmltypes) and unused QML modules
# deployed by windeployqt into $BinDir. Pure on $BinDir.
function Remove-ZincUnusedWindowsDeployFiles([string]$BinDir) {
    $sqlDriversDir = Join-Path $BinDir "sqldrivers"
    if (Test-Path -LiteralPath $sqlDriversDir -PathType Container) {
        Get-ChildItem -LiteralPath $sqlDriversDir -File -Filter "*.dll" |
            Where-Object { $_.Name -notin @("qsqlite.dll", "qsqlited.dll") } |
            Remove-Item -Force
    }

    $qmlDir = Join-Path $BinDir "qml"
    if (Test-Path -LiteralPath $qmlDir -PathType Container) {
        Get-ChildItem -LiteralPath $qmlDir -Recurse -File -Filter "*.qmltypes" |
            Remove-Item -Force

        $unusedQmlDirs = @(
            "QtNetwork",
            "QtQml/XmlListModel",
            "QtQuick/Effects",
            "QtQuick/LocalStorage",
            "QtQuick/Particles",
            "QtQuick/Shapes",
            "QtQuick/Timeline",
            "QtQuick/VectorImage",
            "QtQuick/tooling",
            "QtQuick/Controls/FluentWinUI3",
            "QtQuick/Controls/Imagine",
            "QtQuick/Controls/Universal",
            "QtQuick/Controls/Material",
            "QtQuick/Controls/designer"
        )
        foreach ($relDir in $unusedQmlDirs) {
            $fullDir = Join-Path $qmlDir $relDir
            if (Test-Path -LiteralPath $fullDir) {
                Remove-Item -LiteralPath $fullDir -Recurse -Force
            }
        }
    }
}

# Configures, builds and windeployqt-deploys zinc.exe and the extension helper; returns
# zinc.exe's path.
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
    Write-Host "ICU:   $(if ($Toolchain.IcuRoot) { $Toolchain.IcuRoot } else { '(none)' })"
    Write-Host "CMake: $($Toolchain.CMake)"
    Write-Host "Ninja: $($Toolchain.Ninja)"

    # CMake wants forward slashes.
    $qtDir = $Toolchain.QtDir.Replace('\', '/')
    $mingwDir = $Toolchain.MingwDir.Replace('\', '/')
    $env:Path = "$($Toolchain.MingwDir)\bin;" + $env:Path

    $cmakeArgs = @(
        "-S", $RepoRoot,
        "-B", $BuildDir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=$Config",
        "-DCMAKE_MAKE_PROGRAM:FILEPATH=$($Toolchain.Ninja.Replace('\', '/'))",
        "-DCMAKE_PREFIX_PATH=$qtDir",
        "-DQt6_DIR=$qtDir/lib/cmake/Qt6",
        "-DZINC_BUILD_TESTS=OFF",
        "-DZINC_EXTENSIONS=ON",
        "-DZINC_GAMBIT_HELPER=$(if (Test-ZincPackageGambit) { 'ON' } else { 'OFF' })",
        "-DCMAKE_C_COMPILER:FILEPATH=$mingwDir/bin/gcc.exe",
        "-DCMAKE_CXX_COMPILER:FILEPATH=$mingwDir/bin/g++.exe"
    )
    if ($Toolchain.IcuRoot) {
        $cmakeArgs += "-DICU_ROOT=$($Toolchain.IcuRoot.Replace('\', '/'))"
    }
    # LTO is opt-in on Windows (ZINC_LTO=ON): MinGW GCC 13.1 hits an internal compiler error
    # (binds_to_current_def_p, symtab.cc) in the LTO link of zinc.exe. Passed explicitly either
    # way so a reused build dir does not keep an old cached value.
    if ($Config -eq "Release" -and ("$env:ZINC_LTO".ToUpperInvariant() -eq "ON")) {
        $cmakeArgs += "-DZINC_LTO=ON"
    } else {
        $cmakeArgs += "-DZINC_LTO=OFF"
    }

    Invoke-ZincNative $Toolchain.CMake $cmakeArgs

    Invoke-ZincNative $Toolchain.Ninja @("-C", $BuildDir)

    $binDir = Join-Path $BuildDir "bin"
    Assert-ZincShippedExecutables $binDir "the build did not produce it (is ZINC_EXTENSIONS ON, and ZINC_GAMBIT_HELPER unless ZINC_PACKAGE_GAMBIT=OFF, which needs MSYS2 sh and make at C:\msys64 or -DZINC_GAMBIT_MSYS_ROOT?)."
    if ($Config -eq "Release") {
        Invoke-ZincWindowsStrip -BinDir $binDir -MingwDir $Toolchain.MingwDir
    }
    $zincExe = Join-Path $binDir "zinc.exe"
    $deployArgs = @()
    if ($Config -eq "Release") { $deployArgs += "--release" }
    Invoke-ZincNative (Join-Path $Toolchain.QtDir "bin/windeployqt.exe") ($deployArgs + @(
        "--no-translations",
        "--no-system-d3d-compiler",
        "--no-opengl-sw",
        "--qmldir=$(Join-Path $RepoRoot 'qml')"
    ) + (Get-ZincShippedExecutables $binDir))
    Remove-ZincUnusedWindowsDeployFiles $binDir
    return $zincExe
}

# Reads X.Y.Z from the project() call in CMakeLists.txt text.
function Get-ZincProjectVersion([string]$CMakeListsText) {
    $version = [regex]::Match($CMakeListsText, 'project\(zinc VERSION ([0-9.]+)').Groups[1].Value
    if (-not $version) {
        throw "Could not read the project version from CMakeLists.txt."
    }
    return $version
}

# Paths and binarycreator arguments for packaging <BuildDir>/bin into
# install/wininstaller/Zinc-v<Version>.exe. Pure: touches nothing on disk.
function Get-ZincInstallerPlan {
    param(
        [Parameter(Mandatory = $true)] [string]$RepoRoot,
        [Parameter(Mandatory = $true)] [string]$BuildDir,
        [Parameter(Mandatory = $true)] [string]$IfwDir,
        [Parameter(Mandatory = $true)] [string]$Version
    )

    $installerDir = Join-Path $RepoRoot "install/wininstaller"
    $packageDir = Join-Path $installerDir "packages/Zinc"
    $outputExe = Join-Path $installerDir "Zinc-v$Version.exe"
    return [pscustomobject]@{
        SourceDir     = Join-Path $BuildDir "bin"
        DataDir       = Join-Path $packageDir "data"
        LicenseSource = Join-Path $RepoRoot "LICENSES/GPL-3.0.txt"
        LicenseTarget = Join-Path $packageDir "meta/GPL-3.0.txt"
        OutputExe     = $outputExe
        BinaryCreator = Join-Path $IfwDir "bin/binarycreator.exe"
        Arguments     = @(
            "--offline-only",
            "--compression", "5",
            "-c", (Join-Path $installerDir "config/config.xml"),
            "-t", (Join-Path $IfwDir "bin/installerbase.exe"),
            "-p", (Join-Path $installerDir "packages"),
            $outputExe
        )
    }
}

# Mirrors the deployed bin/ into the installer package's data/ (removing stale
# files) and copies the license shown by the installer.
function Copy-ZincInstallerPayload {
    param([Parameter(Mandatory = $true)] $Plan)

    Assert-ZincShippedExecutables $Plan.SourceDir "build the release first (scripts/build_windows_release.ps1)."
    # robocopy exit codes below 8 mean success.
    & robocopy $Plan.SourceDir $Plan.DataDir /MIR /NFL /NDL /NJH /NJS /NP | Out-Host
    if ($LASTEXITCODE -ge 8) {
        throw "robocopy failed with exit code $LASTEXITCODE."
    }
    $global:LASTEXITCODE = 0
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Plan.LicenseTarget) | Out-Null
    Copy-Item -LiteralPath $Plan.LicenseSource -Destination $Plan.LicenseTarget -Force
}

# Packages an already deployed <BuildDir>/bin into the Windows installer; returns its path.
function New-ZincWindowsInstaller {
    param(
        [Parameter(Mandatory = $true)] [string]$RepoRoot,
        [Parameter(Mandatory = $true)] [string]$BuildDir,
        [string]$IfwDir = ""
    )

    if (-not $IfwDir) {
        throw "Qt Installer Framework not found under <QtRoot>\Tools\QtInstallerFramework. Pass -IfwDir."
    }
    $version = Get-ZincProjectVersion (Get-Content (Join-Path $RepoRoot "CMakeLists.txt") -Raw)
    $plan = Get-ZincInstallerPlan -RepoRoot $RepoRoot -BuildDir $BuildDir -IfwDir $IfwDir -Version $version
    Write-Host "IFW:   $IfwDir"
    Copy-ZincInstallerPayload -Plan $plan
    # binarycreator refuses to overwrite an existing installer.
    if (Test-Path -LiteralPath $plan.OutputExe) {
        Remove-Item -LiteralPath $plan.OutputExe -Force
    }
    Invoke-ZincNative $plan.BinaryCreator $plan.Arguments
    return $plan.OutputExe
}
