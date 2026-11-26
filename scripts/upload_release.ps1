# Uploads Windows release artifacts to the download server with scp (Windows' built-in OpenSSH).
#
# Server details are never stored in the repo. They come from environment
# variables, or from $env:ZINC_UPLOAD_CONFIG (default: ~/.config/Zinc/release-upload.env;
# KEY=VALUE lines; environment variables win):
#   ZINC_UPLOAD_HOST   SSH destination, ideally a Host alias from ~/.ssh/config
#   ZINC_UPLOAD_DIR    The site's releases directory (not the generated _site/);
#                      files go to <dir>/v<version>/
#
# Files are uploaded into the hidden staging folder <dir>/.v<version>.partial/
# and moved into <dir>/v<version>/ once all of them are there, with umask 002
# (files 664, folders 2775). Each file's checksum is merged into
# v<version>/SHA256SUMS. Same remote steps as upload_release.sh; see there.
# Only file names the site recognises are accepted: *x86_64.AppImage,
# *aarch64.AppImage, *mac.zip, *.dmg, *.exe, *win.7z, *windows-x64.zip.
#
# Usage: powershell -ExecutionPolicy Bypass -File scripts/upload_release.ps1 [-Installer] [-Zip] [-Files a,b] [-DryRun]
#   -Installer  install/wininstaller/Zinc-v<version>.exe (from build_windows_release.ps1 -Installer)
#   -Zip        zips build/build-release/bin into build/windows/Zinc-<version>-windows-x64.zip
#   -Files      any other files to upload
#   With none of these, uploads the installer and the zip.
#   -DryRun prints the commands without running them.
# Afterwards, ask the site maintainer to publish the version
# (npm run release:update -- --build).
param(
    [switch]$Installer,
    [switch]$Zip,
    [string[]]$Files = @(),
    [string]$BuildDir = "",
    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
# powershell -File passes "-Files a,b" as a single string.
$Files = @($Files | ForEach-Object { $_ -split "," } | Where-Object { $_ })
if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot "build/build-release"
}

# Wraps a string in single quotes for the remote (POSIX) shell.
function ConvertTo-ShellQuoted([string]$Value) {
    return "'" + ($Value -replace "'", "'\''") + "'"
}

# Reads ZINC_UPLOAD_* keys from the config file without executing it.
# Variables already set in the environment are left alone.
function Import-UploadConfig([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return
    }
    foreach ($line in Get-Content -LiteralPath $Path) {
        $match = [regex]::Match($line, '^\s*(ZINC_UPLOAD_[A-Z_]+)\s*=\s*(.*?)\s*$')
        if (-not $match.Success) {
            continue
        }
        $key = $match.Groups[1].Value
        $value = $match.Groups[2].Value
        $quoted = [regex]::Match($value, '^("|'')(.*)\1$')
        if ($quoted.Success) {
            $value = $quoted.Groups[2].Value
        }
        if (-not [Environment]::GetEnvironmentVariable($key)) {
            [Environment]::SetEnvironmentVariable($key, $value, "Process")
        }
    }
}

# Native commands don't throw on failure, so check the exit code of each one.
function Invoke-Upload([string]$Exe, [string[]]$Arguments) {
    Write-Host "+ $Exe $($Arguments -join ' ')"
    if ($DryRun) {
        return
    }
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE."
    }
}

# One `sha256sum -c` line: "<hash>  <file name>".
function Get-ChecksumLine([string]$File) {
    $hash = (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant()
    return "$hash  $(Split-Path -Leaf $File)"
}

# File names the site lists; it ignores anything else.
function Test-RecognisedName([string]$Name) {
    if ($Name -ceq "SHA256SUMS") {
        return $false
    }
    foreach ($suffix in @("x86_64.AppImage", "aarch64.AppImage", "mac.zip", ".dmg", ".exe", "win.7z", "windows-x64.zip")) {
        if ($Name.EndsWith($suffix, [StringComparison]::Ordinal)) {
            return $true
        }
    }
    return $false
}

# Remote shell command that empties the staging folder (left over from an
# interrupted upload) and creates it 2775. Same as prepare_command in upload_release.sh.
function Get-PrepareCommand([string]$Base, [string]$Staging) {
    $q = ConvertTo-ShellQuoted $Staging
    return "umask 002 && cd $(ConvertTo-ShellQuoted $Base) && rm -rf $q && mkdir $q && chmod 2775 $q"
}

# Remote shell command that publishes the staged files: writes the staging
# SHA256SUMS from <final>/SHA256SUMS without the lines for the given file names
# (the name starts at column 67) plus the new lines, makes the files 664, then
# renames the staging folder to <final>, or, when <final> exists, renames each
# file into it. Same command as finalize_command in upload_release.sh; it has
# no double quotes, which Windows PowerShell would mangle for ssh.
function Get-FinalizeCommand([string]$Base, [string]$Staging, [string]$Final, [string[]]$Names, [string[]]$Lines) {
    $quotedLines = ($Lines | ForEach-Object { ConvertTo-ShellQuoted $_ }) -join " "
    $staged = (@($Names | ForEach-Object { ConvertTo-ShellQuoted "$Staging/$_" }) + (ConvertTo-ShellQuoted "$Staging/SHA256SUMS")) -join " "
    $qStaging = ConvertTo-ShellQuoted $Staging
    $qFinal = ConvertTo-ShellQuoted $Final
    $qOldSums = ConvertTo-ShellQuoted "$Final/SHA256SUMS"
    $awk = 'BEGIN { n = split(names, a, sep); for (i = 1; i <= n; i++) drop[a[i]] = 1 } !(substr($0, 67) in drop)'
    return "umask 002 && cd $(ConvertTo-ShellQuoted $Base) && { if [ -f $qOldSums ]; then awk -v sep=/ -v names=$(ConvertTo-ShellQuoted ($Names -join '/')) '$awk' $qOldSums; fi && printf '%s\n' $quotedLines; } > $(ConvertTo-ShellQuoted "$Staging/SHA256SUMS") && chmod 664 $staged && if [ -d $qFinal ]; then mv -f $staged $qFinal/ && rmdir $qStaging; else mv $qStaging $qFinal; fi"
}

$configPath = $env:ZINC_UPLOAD_CONFIG
if (-not $configPath) {
    $configPath = Join-Path $HOME ".config/Zinc/release-upload.env"
}
Import-UploadConfig $configPath
$uploadHost = $env:ZINC_UPLOAD_HOST
$uploadDir = $env:ZINC_UPLOAD_DIR
if (-not $uploadHost) {
    throw "Set ZINC_UPLOAD_HOST (environment or $configPath)."
}
if (-not $uploadDir) {
    throw "Set ZINC_UPLOAD_DIR (environment or $configPath)."
}
if ("/$uploadDir/" -match '[\\/]_site[\\/]') {
    throw "ZINC_UPLOAD_DIR ($uploadDir) is inside _site/, the site's build output, which is wiped on every build; use the releases directory."
}

$version = [regex]::Match(
    (Get-Content (Join-Path $repoRoot "CMakeLists.txt") -Raw),
    'project\(zinc VERSION ([0-9]+\.[0-9]+\.[0-9]+)[ )]'
).Groups[1].Value
if (-not $version) {
    # Plain X.Y.Z only: the site ignores version folders with suffixes like -rc1.
    throw "Could not read a plain X.Y.Z project version from CMakeLists.txt."
}

if (-not $Installer -and -not $Zip -and $Files.Count -eq 0) {
    $Installer = $true
    $Zip = $true
}

$artifacts = @()
if ($Installer) {
    $artifacts += Join-Path $repoRoot "install/wininstaller/Zinc-v$version.exe"
}
if ($Zip) {
    $binDir = Join-Path $BuildDir "bin"
    # The portable zip ships the app and the desktop extension helper.
    foreach ($exe in "zinc.exe", "zinc-extension-host.exe") {
        if (-not (Test-Path -LiteralPath (Join-Path $binDir $exe))) {
            throw "Missing release build: $binDir\$exe (run scripts/build_windows_release.ps1)."
        }
    }
    $zipDir = Join-Path $repoRoot "build/windows"
    $zipPath = Join-Path $zipDir "Zinc-$version-windows-x64.zip"
    if (-not $DryRun) {
        New-Item -ItemType Directory -Force -Path $zipDir | Out-Null
        Compress-Archive -Path (Join-Path $binDir "*") -DestinationPath $zipPath -Force
    }
    Write-Host "Portable zip: $zipPath"
    $artifacts += $zipPath
}
$artifacts += $Files

foreach ($file in $artifacts) {
    if (-not $DryRun -and -not (Test-Path -LiteralPath $file -PathType Leaf)) {
        throw "Missing artifact: $file"
    }
    $name = Split-Path -Leaf $file
    if (-not (Test-RecognisedName $name)) {
        throw "The site ignores $name; names must end in x86_64.AppImage, aarch64.AppImage, mac.zip, .dmg, .exe, win.7z or windows-x64.zip."
    }
}
if ($artifacts.Count -eq 0) {
    throw "Nothing to upload."
}

$remoteBase = $uploadDir.TrimEnd("/")
$versionDir = "v$version"
$stagingDir = ".$versionDir.partial"

$names = @($artifacts | ForEach-Object { Split-Path -Leaf $_ })
if ($DryRun) {
    # Artifacts may not exist yet in a dry run (the zip isn't built).
    $lines = @($names | ForEach-Object { "<sha256>  $_" })
} else {
    $lines = @($artifacts | ForEach-Object { Get-ChecksumLine $_ })
}

Invoke-Upload "ssh" @($uploadHost, (Get-PrepareCommand $remoteBase $stagingDir))
foreach ($file in $artifacts) {
    Invoke-Upload "scp" @($file, "${uploadHost}:$remoteBase/$stagingDir/$(Split-Path -Leaf $file)")
}
Invoke-Upload "ssh" @($uploadHost, (Get-FinalizeCommand $remoteBase $stagingDir $versionDir $names $lines))

Write-Host "Uploaded to ${uploadHost}:$remoteBase/$versionDir/"
Write-Host "Next: ask the site maintainer to publish $versionDir (npm run release:update -- --build)."
