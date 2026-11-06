# Uploads Windows release artifacts to a download server with scp (Windows' built-in OpenSSH).
#
# Server details are never stored in the repo. They come from environment
# variables, or from $env:ZINC_UPLOAD_CONFIG (default: ~/.config/Zinc/release-upload.env;
# KEY=VALUE lines; environment variables win):
#   ZINC_UPLOAD_HOST   SSH destination, ideally a Host alias from ~/.ssh/config
#   ZINC_UPLOAD_DIR    Remote base directory; files go to <dir>/v<version>/
#
# Each uploaded file's checksum is merged into <dir>/v<version>/SHA256SUMS
# (`sha256sum -c` format), replacing any older line for the same file name.
#
# Usage: powershell -ExecutionPolicy Bypass -File scripts/upload_release.ps1 [-Installer] [-Zip] [-Files a,b] [-Latest] [-DryRun]
#   -Installer  install/wininstaller/Zinc-v<version>.exe (from build_windows_release.ps1 -Installer)
#   -Zip        zips build/build-release/bin into build/windows/Zinc-<version>-windows-x64.zip
#   -Files      any other files to upload
#   With none of these, uploads the installer and the zip.
#   -Latest points <dir>/latest at <dir>/v<version> after the upload.
#   -DryRun prints the commands without running them.
param(
    [switch]$Installer,
    [switch]$Zip,
    [string[]]$Files = @(),
    [string]$BuildDir = "",
    [switch]$Latest,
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

# Remote shell command that rewrites <dir>/SHA256SUMS: drops the lines for the
# given file names (the name starts at column 67, after the hash and two
# separator characters), appends the new lines, and swaps the file in
# atomically. Same command as sha256sums_merge_command in upload_release.sh;
# it has no double quotes, which Windows PowerShell would mangle for ssh.
function Get-Sha256SumsMergeCommand([string]$Dir, [string[]]$Names, [string[]]$Lines) {
    $quotedLines = ($Lines | ForEach-Object { ConvertTo-ShellQuoted $_ }) -join " "
    $awk = 'BEGIN { n = split(names, a, sep); for (i = 1; i <= n; i++) drop[a[i]] = 1 } !(substr($0, 67) in drop)'
    return "cd $(ConvertTo-ShellQuoted $Dir) && touch SHA256SUMS && { awk -v sep=/ -v names=$(ConvertTo-ShellQuoted ($Names -join '/')) '$awk' SHA256SUMS && printf '%s\n' $quotedLines; } > SHA256SUMS.part && chmod 644 SHA256SUMS.part && mv -f SHA256SUMS.part SHA256SUMS"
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

$version = [regex]::Match(
    (Get-Content (Join-Path $repoRoot "CMakeLists.txt") -Raw),
    'project\(zinc VERSION ([0-9.]+)'
).Groups[1].Value
if (-not $version) {
    throw "Could not read the project version from CMakeLists.txt."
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
    if (-not (Test-Path -LiteralPath (Join-Path $binDir "zinc.exe"))) {
        throw "Missing release build: $binDir\zinc.exe (run scripts/build_windows_release.ps1)."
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
}

$remoteBase = $uploadDir.TrimEnd("/")
$versionDir = "v$version"
$remoteDir = "$remoteBase/$versionDir"

Invoke-Upload "ssh" @($uploadHost, "mkdir -p $(ConvertTo-ShellQuoted $remoteDir)")

foreach ($file in $artifacts) {
    # Upload under a temporary name and rename, so a partial upload never
    # appears under the final file name.
    $remoteFile = "$remoteDir/$(Split-Path -Leaf $file)"
    Invoke-Upload "scp" @($file, "${uploadHost}:$remoteFile.part")
    Invoke-Upload "ssh" @($uploadHost, "chmod 644 $(ConvertTo-ShellQuoted "$remoteFile.part") && mv -f $(ConvertTo-ShellQuoted "$remoteFile.part") $(ConvertTo-ShellQuoted $remoteFile)")
}

if ($artifacts.Count -gt 0) {
    $names = @($artifacts | ForEach-Object { Split-Path -Leaf $_ })
    if ($DryRun) {
        # Artifacts may not exist yet in a dry run (the zip isn't built).
        $lines = @($names | ForEach-Object { "<sha256>  $_" })
    } else {
        $lines = @($artifacts | ForEach-Object { Get-ChecksumLine $_ })
    }
    Invoke-Upload "ssh" @($uploadHost, (Get-Sha256SumsMergeCommand $remoteDir $names $lines))
}

if ($Latest) {
    Invoke-Upload "ssh" @($uploadHost, "ln -sfn $(ConvertTo-ShellQuoted $versionDir) $(ConvertTo-ShellQuoted "$remoteBase/latest")")
}

Write-Host "Uploaded to ${uploadHost}:$remoteDir/"
