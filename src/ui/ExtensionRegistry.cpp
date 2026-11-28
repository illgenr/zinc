#include "ui/ExtensionRegistry.hpp"

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QFileSystemWatcher>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#if defined(ZINC_HAS_EXTENSIONS)
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/ExtensionScan.hpp"
#include "extensions/GambitInit.hpp"
#endif

#include "ui/SchemeReplController.hpp"

namespace zinc::ui {

namespace {

const QString kDisabledKey = QStringLiteral("extensions/disabled");  // i18n-ignore: settings key

QString settingsPath(const QString& directory) {
    return QDir(directory).filePath(QStringLiteral("extensions.ini"));  // i18n-ignore: file name
}

#if defined(ZINC_HAS_EXTENSIONS)
QVariantMap toVariant(const extensions::ScannedExtension& scanned, bool enabled) {
    QVariantList issues;
    for (const auto& issue : scanned.issues) {
        issues.append(QVariantMap{{QStringLiteral("code"), issue.code},
                                  {QStringLiteral("path"), issue.path},
                                  {QStringLiteral("message"), issue.message}});
    }
    QVariantList commands;
    QString id;
    QString name = scanned.folderName;
    QString version;
    QString description;
    QString runtime = extensions::schemeRuntimeId(extensions::SchemeRuntimeKind::Biwa);
    if (scanned.manifest) {
        const auto& m = *scanned.manifest;
        id = m.id;
        name = m.name;
        version = m.version;
        description = m.description;
        runtime = extensions::schemeRuntimeId(m.runtime);
        for (const auto& command : m.commands) {
            commands.append(QVariantMap{{QStringLiteral("id"), command.id},
                                        {QStringLiteral("title"), command.title},
                                        {QStringLiteral("capabilities"), command.capabilities}});
        }
    }
    return QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("version"), version},
        {QStringLiteral("description"), description},
        {QStringLiteral("runtime"), runtime},
        {QStringLiteral("folderName"), scanned.folderName},
        {QStringLiteral("folderPath"), scanned.folderPath},
        {QStringLiteral("valid"), scanned.valid()},
        {QStringLiteral("enabled"), scanned.valid() && enabled},
        {QStringLiteral("commands"), commands},
        {QStringLiteral("issues"), issues},
    };
}
#endif

}  // namespace

ExtensionRegistry::ExtensionRegistry(const QString& directory, QObject* parent)
    : QObject(parent),
      directory_(directory),
      discoveryDisabled_(qEnvironmentVariableIntValue("ZINC_DISABLE_EXTENSIONS") != 0) {
    reloadTimer_ = new QTimer(this);
    reloadTimer_->setSingleShot(true);
    reloadTimer_->setInterval(250);
    connect(reloadTimer_, &QTimer::timeout, this, &ExtensionRegistry::reload);
#if defined(ZINC_HAS_EXTENSIONS)
    gambitHelperProgram_ =
        extensions::ExtensionHostClient::defaultHelperProgram(extensions::SchemeRuntimeKind::Gambit);
#endif
    connect(&SchemeReplEvents::instance(), &SchemeReplEvents::gambitTimeoutMsChanged, this,
            &ExtensionRegistry::gambitTimeoutMsChanged);
    refreshGambitStatus();
    reload();
}

ExtensionRegistry::~ExtensionRegistry() = default;

ExtensionRegistry* ExtensionRegistry::create(QQmlEngine* engine, QJSEngine*) {
    static ExtensionRegistry instance(defaultDirectory());
    engine->setObjectOwnership(&instance, QQmlEngine::CppOwnership);
    return &instance;
}

QString ExtensionRegistry::defaultDirectory() {
    const QString overrideDir = qEnvironmentVariable("ZINC_EXTENSIONS_DIR");
    if (!overrideDir.isEmpty()) {
        return QDir(overrideDir).absolutePath();
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath(QStringLiteral("extensions"));  // i18n-ignore: folder name
}

bool ExtensionRegistry::available() const {
#if defined(ZINC_HAS_EXTENSIONS)
    return true;
#else
    return false;
#endif
}

void ExtensionRegistry::reload() {
    QVariantList next;
#if defined(ZINC_HAS_EXTENSIONS)
    if (!discoveryDisabled_) {
        const QStringList disabled = disabledIds();
        for (const auto& scanned : extensions::scanExtensionsDirectory(directory_)) {
            const bool enabled = !scanned.manifest || !disabled.contains(scanned.manifest->id);
            next.append(toVariant(scanned, enabled));
        }
    }
    watchDirectory();
#endif
    if (next != extensions_) {
        extensions_ = next;
        emit extensionsChanged();
    }
}

bool ExtensionRegistry::isExtensionEnabled(const QString& id) const {
    for (const QVariant& item : extensions_) {
        const QVariantMap map = item.toMap();
        if (map.value(QStringLiteral("id")).toString() == id) {
            return map.value(QStringLiteral("enabled")).toBool();
        }
    }
    return false;
}

bool ExtensionRegistry::setExtensionEnabled(const QString& id, bool enabled) {
    if (id.isEmpty() || directory_.isEmpty()) {
        return false;
    }
    qsizetype index = -1;
    for (qsizetype i = 0; i < extensions_.size(); ++i) {
        if (extensions_.at(i).toMap().value(QStringLiteral("id")).toString() == id) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return false;
    }
    QVariantMap entry = extensions_.at(index).toMap();
    if (!entry.value(QStringLiteral("valid")).toBool()
        || entry.value(QStringLiteral("enabled")).toBool() == enabled) {
        return false;
    }
    QStringList disabled = disabledIds();
    disabled.removeAll(id);
    if (!enabled) {
        disabled.append(id);
    }
    disabled.sort();
    writeDisabledIds(disabled);

    entry.insert(QStringLiteral("enabled"), enabled);
    extensions_[index] = entry;
    emit extensionsChanged();
    emit extensionEnabledChanged(id, enabled);
    return true;
}

bool ExtensionRegistry::openDirectory() {
    if (!available() || directory_.isEmpty() || !QDir().mkpath(directory_)) {
        return false;
    }
    watchDirectory();
    return QDesktopServices::openUrl(QUrl::fromLocalFile(directory_));
}

QStringList ExtensionRegistry::disabledIds() const {
    const QSettings settings(settingsPath(directory_), QSettings::IniFormat);
    return settings.value(kDisabledKey).toStringList();
}

void ExtensionRegistry::writeDisabledIds(const QStringList& ids) {
    QDir().mkpath(directory_);
    QSettings settings(settingsPath(directory_), QSettings::IniFormat);
    settings.setValue(kDisabledKey, ids);
    settings.sync();
}

void ExtensionRegistry::watchDirectory() {
    if (discoveryDisabled_ || directory_.isEmpty() || !QDir(directory_).exists()) {
        return;
    }
    if (!watcher_) {
        watcher_ = new QFileSystemWatcher(this);
        connect(watcher_, &QFileSystemWatcher::directoryChanged, reloadTimer_,
                qOverload<>(&QTimer::start));
    }
    if (!watcher_->directories().contains(directory_)) {
        watcher_->addPath(directory_);
    }
}

}  // namespace zinc::ui

namespace zinc::ui {

bool ExtensionRegistry::gambitAvailable() const { return gambitAvailable_; }

QString ExtensionRegistry::gambitInitPath() const {
#if defined(ZINC_HAS_EXTENSIONS)
    return extensions::gambitInitPath();
#else
    return {};
#endif
}

bool ExtensionRegistry::gambitInitExists() const {
    const QString path = gambitInitPath();
    return !path.isEmpty() && QFileInfo::exists(path);
}

bool ExtensionRegistry::gitFound() const { return gitFound_; }

int ExtensionRegistry::gambitTimeoutMs() const {
    return SchemeReplController::storedGambitTimeoutMs();
}

void ExtensionRegistry::setGambitTimeoutMs(int ms) {
    SchemeReplController::storeGambitTimeoutMs(ms);
}

QString ExtensionRegistry::gambitInitTemplate() {
    return QStringLiteral(
        ";; Zinc Gambit init file.\n"  // i18n-ignore: file template
        ";; It runs at the start of each Gambit session (REPL cell) on this device only;\n"  // i18n-ignore: file template
        ";; it is never synced to other devices.\n"  // i18n-ignore: file template
        ";; Example, to load a package from a Git repository (needs Git):\n"  // i18n-ignore: file template
        ";; (import (github.com/user/lib))\n");  // i18n-ignore: file template
}

void ExtensionRegistry::setGambitHelperProgram(const QString& program) {
    gambitHelperProgram_ = program;
    refreshGambitStatus();
}

void ExtensionRegistry::refreshGambitStatus() {
#if defined(ZINC_HAS_EXTENSIONS)
    gambitAvailable_ = QFileInfo(gambitHelperProgram_).isExecutable();
#else
    gambitAvailable_ = false;
#endif
    gitFound_ = !QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty();  // i18n-ignore: program name
    emit gambitStatusChanged();
}

bool ExtensionRegistry::openUrl(const QUrl& url) const {
    return urlOpener_ ? urlOpener_(url) : QDesktopServices::openUrl(url);
}

bool ExtensionRegistry::openGambitInit() {
    const QString path = gambitInitPath();
    if (path.isEmpty()) {
        return false;
    }
    if (!QFileInfo::exists(path)) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            return false;
        }
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Text)) {
            return false;
        }
        file.write(gambitInitTemplate().toUtf8());
        file.close();
        emit gambitStatusChanged();
    }
    return openUrl(QUrl::fromLocalFile(path));
}

bool ExtensionRegistry::showGambitInitFolder() {
    const QString path = gambitInitPath();
    if (path.isEmpty()) {
        return false;
    }
    const QString dir = QFileInfo(path).absolutePath();
    return QDir().mkpath(dir) && openUrl(QUrl::fromLocalFile(dir));
}

}  // namespace zinc::ui
