# Installs a downloaded, checksum-verified Zinc update after Zinc exits, then optionally
# relaunches it. Zinc extracts this script from its resources and starts it detached.
#
# The installer is the Qt Installer Framework setup (install/wininstaller). It runs
# unattended; its component script finds the existing install, purges it after the
# zinc.purge.existing question (answered Yes here) and reinstalls to the same folder.
# -Elevate 1 requests UAC when the install folder is not writable by the user.
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$AppPath,
    [int]$Relaunch = 1,
    [int]$Elevate = 0,
    [string]$LogPath = ""
)

function Write-Log([string]$Message) {
    if ($LogPath) {
        $line = "{0} {1}" -f (Get-Date -Format "yyyy-MM-ddTHH:mm:ss"), $Message
        try { Add-Content -LiteralPath $LogPath -Value $line } catch { }
    }
}

function Start-Zinc {
    if ($Relaunch -eq 1 -and (Test-Path -LiteralPath $AppPath)) {
        Write-Log "relaunching $AppPath"
        Start-Process -FilePath $AppPath -WorkingDirectory (Split-Path -Parent $AppPath)
    }
}

Write-Log "installing $Installer over $AppPath"

# Wait up to two minutes for Zinc to exit, so the installer can replace its files.
$process = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
if ($process) {
    if (-not $process.WaitForExit(120000)) {
        Write-Log "update failed: Zinc (pid $ProcessId) did not exit"
        exit 1
    }
}

$arguments = @(
    "install",
    "--accept-licenses",
    "--confirm-command",
    "--default-answer",
    "--auto-answer", "zinc.purge.existing=Yes"
)

try {
    $options = @{
        FilePath     = $Installer
        ArgumentList = $arguments
        Wait         = $true
        PassThru     = $true
        WindowStyle  = "Hidden"
    }
    if ($Elevate -eq 1) { $options["Verb"] = "RunAs" }
    $setup = Start-Process @options
    if ($setup.ExitCode -ne 0) {
        Write-Log "update failed: installer exited with code $($setup.ExitCode)"
    } else {
        Write-Log "update installed"
        Remove-Item -LiteralPath $Installer -ErrorAction SilentlyContinue
    }
} catch {
    # Includes the user declining the UAC prompt; the old version is still installed.
    Write-Log "update failed: $($_.Exception.Message)"
}

Start-Zinc
