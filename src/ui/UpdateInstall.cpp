#include "ui/UpdateInstall.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryFile>

namespace zinc::ui::update {

namespace {

// QFileInfo::isWritable is unreliable for directories on Windows (it ignores ACLs), so try
// to create a file there.
bool dir_accepts_new_files(const QString& dirPath) {
    if (!QFileInfo(dirPath).isDir()) {
        return false;
    }
    QTemporaryFile probe(QDir(dirPath).filePath(QStringLiteral(".zinc-update-probe-XXXXXX")));
    return probe.open();
}

InstallTarget app_image_target(const QString& appImagePath) {
    const QFileInfo info(appImagePath);
    if (appImagePath.isEmpty() || !info.isFile() || !dir_accepts_new_files(info.absolutePath())) {
        return {};
    }
    return {InstallKind::AppImage, info.absoluteFilePath(), false};
}

InstallTarget windows_target(const QString& applicationFilePath) {
    const QFileInfo exe(applicationFilePath);
    const QDir dir = exe.absoluteDir();
    // Only installer-based installs have the IFW maintenance tool; a portable zip does not.
    if (!QFileInfo::exists(dir.filePath(QStringLiteral("maintenancetool.exe")))) {
        return {};
    }
    return {InstallKind::WindowsInstaller, exe.absoluteFilePath(), !dir_accepts_new_files(dir.absolutePath())};
}

InstallTarget mac_target(const QString& applicationFilePath) {
    // <bundle>.app/Contents/MacOS/<exe>
    const QString bundle = QDir::cleanPath(QFileInfo(applicationFilePath).absolutePath()
                                           + QStringLiteral("/../.."));
    const QFileInfo bundleInfo(bundle);
    if (!bundle.endsWith(QLatin1String(".app"), Qt::CaseInsensitive) || !bundleInfo.isDir()
        || !dir_accepts_new_files(bundleInfo.absolutePath())) {
        return {};
    }
    return {InstallKind::MacBundle, bundleInfo.absoluteFilePath(), false};
}

QString kind_argument(InstallKind kind) {
    switch (kind) {
    case InstallKind::AppImage: return QStringLiteral("appimage");
    case InstallKind::MacBundle: return QStringLiteral("macos");
    case InstallKind::WindowsInstaller: return QStringLiteral("windows");
    case InstallKind::None: break;
    }
    return {};
}

QString flag(bool value) {
    return value ? QStringLiteral("1") : QStringLiteral("0");
}

} // namespace

QString installModeKey(InstallMode mode) {
    switch (mode) {
    case InstallMode::Automatic: return QStringLiteral("automatic");
    case InstallMode::Manual: return QStringLiteral("manual");
    case InstallMode::Ask: break;
    }
    return QStringLiteral("ask");
}

InstallMode parseInstallMode(const QString& key) {
    if (key == QLatin1String("automatic")) return InstallMode::Automatic;
    if (key == QLatin1String("manual")) return InstallMode::Manual;
    return InstallMode::Ask;
}

AutomaticAction automaticAction(InstallMode mode, bool available, bool canInstall, bool declined) {
    if (!available || mode == InstallMode::Manual) {
        return AutomaticAction::None;
    }
    // Choosing Automatic later overrides an earlier No for this version.
    if (mode == InstallMode::Automatic && canInstall) {
        return AutomaticAction::Install;
    }
    if (declined) {
        return AutomaticAction::None;
    }
    if (!canInstall) {
        return AutomaticAction::Notify;
    }
    return AutomaticAction::Prompt;
}

QString sha256ForFile(const QString& sha256Sums, const QString& fileName) {
    static const QRegularExpression line(QStringLiteral("^([0-9a-fA-F]{64}) [ *](.+)$"));
    const auto lines = sha256Sums.split(QLatin1Char('\n'));
    for (const auto& raw : lines) {
        const auto match = line.match(raw.trimmed());
        if (match.hasMatch() && match.captured(2) == fileName) {
            return match.captured(1).toLower();
        }
    }
    return {};
}

InstallTarget detectInstallTarget(const QString& platformKey,
                                  const QString& applicationFilePath,
                                  const QString& appImagePath) {
    if (platformKey == QLatin1String("linux")) return app_image_target(appImagePath);
    if (platformKey == QLatin1String("windows")) return windows_target(applicationFilePath);
    if (platformKey == QLatin1String("macos")) return mac_target(applicationFilePath);
    return {};
}

HelperCommand applyHelperCommand(const InstallTarget& target,
                                 const QString& scriptPath,
                                 const QString& packagePath,
                                 qint64 pid,
                                 bool relaunch,
                                 const QString& logPath) {
    const QStringList shellArguments{scriptPath, QString::number(pid), kind_argument(target.kind),
                                     QDir::toNativeSeparators(packagePath), target.targetPath,
                                     flag(relaunch), logPath};
    switch (target.kind) {
    case InstallKind::AppImage: {
        // Drop the image's variables with env(1) rather than in Zinc's own process: an
        // appimage-builder AppImage preloads an exec hook that crashes (strdup(NULL)) when
        // it sees a variable it tracks removed from the new environment, so the helper
        // never starts. env runs outside the image, where the hook has already restored
        // the session's original values.
        QStringList arguments;
        const auto names = appImageEnvironmentToRemove();
        for (const auto& name : names) {
            arguments << QStringLiteral("-u") << name;
        }
        arguments << QStringLiteral("/bin/sh") << shellArguments;
        return {QStringLiteral("/usr/bin/env"), arguments};
    }
    case InstallKind::MacBundle:
        return {QStringLiteral("/bin/sh"), shellArguments};
    case InstallKind::WindowsInstaller:
        return {QStringLiteral("powershell.exe"),
                {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                 QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                 QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"),
                 QStringLiteral("-File"), QDir::toNativeSeparators(scriptPath),
                 QStringLiteral("-ProcessId"), QString::number(pid),
                 QStringLiteral("-Installer"), QDir::toNativeSeparators(packagePath),
                 QStringLiteral("-AppPath"), QDir::toNativeSeparators(target.targetPath),
                 QStringLiteral("-Relaunch"), flag(relaunch),
                 QStringLiteral("-Elevate"), flag(target.needsElevation),
                 QStringLiteral("-LogPath"), QDir::toNativeSeparators(logPath)}};
    case InstallKind::None:
        break;
    }
    return {};
}

QStringList appImageEnvironmentToRemove() {
    return {QStringLiteral("APPIMAGE"), QStringLiteral("APPDIR"), QStringLiteral("ARGV0"),
            QStringLiteral("OWD"), QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("LD_PRELOAD"),
            QStringLiteral("QT_PLUGIN_PATH"), QStringLiteral("QML2_IMPORT_PATH"),
            QStringLiteral("QML_IMPORT_PATH"), QStringLiteral("QT_QPA_PLATFORM_PLUGIN_PATH"),
            QStringLiteral("GDK_PIXBUF_MODULE_FILE"), QStringLiteral("GIO_MODULE_DIR"),
            QStringLiteral("GSETTINGS_SCHEMA_DIR"), QStringLiteral("PYTHONHOME"),
            QStringLiteral("PYTHONPATH")};
}

QString helperScriptResource(InstallKind kind) {
    switch (kind) {
    case InstallKind::AppImage:
    case InstallKind::MacBundle:
        return QStringLiteral(":/zinc/updater/apply_update.sh");
    case InstallKind::WindowsInstaller:
        return QStringLiteral(":/zinc/updater/apply_update.ps1");
    case InstallKind::None:
        break;
    }
    return {};
}

} // namespace zinc::ui::update
