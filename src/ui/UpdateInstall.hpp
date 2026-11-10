#pragma once

#include <QString>
#include <QStringList>

// Pure helpers for the desktop self-updater: where this copy of Zinc is installed, whether
// it can replace itself, what to do with a newly found version, and the detached helper
// command that installs a downloaded package after Zinc exits.
namespace zinc::ui::update {

// How this copy of Zinc can be replaced. None means updates open the download page instead.
enum class InstallKind { None, AppImage, WindowsInstaller, MacBundle };

struct InstallTarget {
    InstallKind kind = InstallKind::None;
    // AppImage: the .AppImage file. Windows: zinc.exe in the install dir. macOS: the .app bundle.
    QString targetPath;
    // Windows only: the install dir is not writable by this user, so the installer needs UAC.
    bool needsElevation = false;
};

// User preference for new versions found by the automatic startup check.
enum class InstallMode {
    Ask,       // ask once per new version (Yes / No, with "Don't ask again")
    Automatic, // download, then tell the user Zinc will restart
    Manual,    // no startup check; only "Check for updates" in Settings
};

// What the automatic (startup) check does with its result.
enum class AutomaticAction {
    None,    // nothing to show
    Notify,  // show the "update available" dialog (this copy cannot install itself)
    Prompt,  // ask whether to update automatically
    Install, // download and install without asking
};

[[nodiscard]] QString installModeKey(InstallMode mode);
// Unknown or empty values fall back to Ask.
[[nodiscard]] InstallMode parseInstallMode(const QString& key);

// `declined` is true when the user already said No (or "Don't remind me") to this version.
[[nodiscard]] AutomaticAction automaticAction(InstallMode mode,
                                              bool available,
                                              bool canInstall,
                                              bool declined);

// The lowercase hex SHA-256 listed for `fileName` in `sha256sum` output ("<hash>  <name>" or
// "<hash> *<name>"), or empty when the file is not listed or the hash is malformed.
[[nodiscard]] QString sha256ForFile(const QString& sha256Sums, const QString& fileName);

// `platformKey` is "linux", "windows" or "macos" (see currentDesktopPlatformKey()).
// `appImagePath` is $APPIMAGE (set by the AppImage runtime), empty otherwise.
[[nodiscard]] InstallTarget detectInstallTarget(const QString& platformKey,
                                                const QString& applicationFilePath,
                                                const QString& appImagePath);

struct HelperCommand {
    QString program;
    QStringList arguments;
};

// The detached command that waits for process `pid` to exit, installs `packagePath` over
// `target`, and relaunches Zinc when `relaunch` is true. `scriptPath` is the extracted
// apply_update.sh (Linux, macOS) or apply_update.ps1 (Windows).
[[nodiscard]] HelperCommand applyHelperCommand(const InstallTarget& target,
                                               const QString& scriptPath,
                                               const QString& packagePath,
                                               qint64 pid,
                                               bool relaunch,
                                               const QString& logPath);

// Variables the AppImage runtime and AppRun set for the running image. They point into its
// mount, which disappears when Zinc exits, so the helper and the relaunched AppImage must not
// inherit them.
[[nodiscard]] QStringList appImageEnvironmentToRemove();

// The resource holding the helper script for `kind`, or empty for None.
[[nodiscard]] QString helperScriptResource(InstallKind kind);

} // namespace zinc::ui::update
