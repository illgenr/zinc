#include "ui/ExtensionRegistry.hpp"

#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QFileInfo>
#include <QDir>
#include <QFileSystemWatcher>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>

#if defined(ZINC_HAS_EXTENSIONS)
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/ExtensionManifest.hpp"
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
    QVariantList toolbar;
    QVariantList contextMenu;
    QVariantList statusBar;
    QVariantList panels;
    QString id;
    QString name = scanned.folderName;
    QString version;
    QString description;
    QString entry;
    QString runtime = extensions::schemeRuntimeId(extensions::SchemeRuntimeKind::Biwa);
    if (scanned.manifest) {
        const auto& m = *scanned.manifest;
        id = m.id;
        name = m.name;
        version = m.version;
        description = m.description;
        entry = m.entry;
        runtime = extensions::schemeRuntimeId(m.runtime);
        for (const auto& command : m.commands) {
            commands.append(QVariantMap{{QStringLiteral("id"), command.id},
                                        {QStringLiteral("title"), command.title},
                                        {QStringLiteral("capabilities"), command.capabilities}});
        }
        for (const auto& item : m.contributes.toolbar) {
            toolbar.append(QVariantMap{{QStringLiteral("command"), item.command},
                                       {QStringLiteral("icon"), extensions::iconGlyph(item.icon)},
                                       {QStringLiteral("tooltip"), item.tooltip}});
        }
        for (const auto& item : m.contributes.contextMenu) {
            contextMenu.append(QVariantMap{{QStringLiteral("command"), item.command},
                                           {QStringLiteral("when"), item.when}});
        }
        for (const auto& item : m.contributes.statusBar) {
            statusBar.append(QVariantMap{{QStringLiteral("id"), item.id},
                                         {QStringLiteral("text"), item.text},
                                         {QStringLiteral("command"), item.command}});
        }
        for (const auto& item : m.contributes.panels) {
            panels.append(QVariantMap{{QStringLiteral("id"), item.id},
                                      {QStringLiteral("title"), item.title},
                                      {QStringLiteral("icon"), extensions::iconGlyph(item.icon)}});
        }
    }
    return QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("version"), version},
        {QStringLiteral("description"), description},
        {QStringLiteral("runtime"), runtime},
        {QStringLiteral("entry"), entry},
        {QStringLiteral("folderName"), scanned.folderName},
        {QStringLiteral("folderPath"), scanned.folderPath},
        {QStringLiteral("valid"), scanned.valid()},
        {QStringLiteral("enabled"), scanned.valid() && enabled},
        {QStringLiteral("commands"), commands},
        {QStringLiteral("contributes"), QVariantMap{{QStringLiteral("toolbar"), toolbar},
                                                    {QStringLiteral("contextMenu"), contextMenu},
                                                    {QStringLiteral("statusBar"), statusBar},
                                                    {QStringLiteral("panels"), panels}}},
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
    connect(this, &ExtensionRegistry::extensionsChanged, this, [this] {
        pruneUiState();
        emit statusItemsChanged();
    });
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

QVariantMap ExtensionRegistry::runnablePackage(const QString& packageId) const {
    for (const QVariant& item : extensions_) {
        const QVariantMap package = item.toMap();
        if (package.value(QStringLiteral("id")).toString() == packageId
            && package.value(QStringLiteral("valid")).toBool()
            && package.value(QStringLiteral("enabled")).toBool()) {
            return package;
        }
    }
    return {};
}

namespace {

QString uiKey(const QString& packageId, const QString& itemId) {
    return packageId + QLatin1Char('/') + itemId;
}

QVariantMap contributesOf(const QVariantMap& package) {
    return package.value(QStringLiteral("contributes")).toMap();
}

bool declares(const QVariantMap& package, const QString& point, const QString& id) {
    const QVariantList entries = contributesOf(package).value(point).toList();
    return std::any_of(entries.cbegin(), entries.cend(), [&](const QVariant& e) {
        return e.toMap().value(QStringLiteral("id")).toString() == id;
    });
}

// Each enabled, valid package's `point` entries, tagged with its IDs by `shape`.
template <typename Shape>
QVariantList collect(const QVariantList& extensions, const QString& point, Shape shape) {
    QVariantList out;
    for (const QVariant& item : extensions) {
        const QVariantMap package = item.toMap();
        if (!package.value(QStringLiteral("valid")).toBool() || !package.value(QStringLiteral("enabled")).toBool()) {
            continue;
        }
        for (const QVariant& entry : contributesOf(package).value(point).toList()) {
            out.append(shape(package, entry.toMap()));
        }
    }
    return out;
}

QString commandTitle(const QVariantMap& package, const QString& commandId) {
    for (const QVariant& c : package.value(QStringLiteral("commands")).toList()) {
        if (c.toMap().value(QStringLiteral("id")).toString() == commandId) {
            return c.toMap().value(QStringLiteral("title")).toString();
        }
    }
    return {};
}

}  // namespace

QVariantList ExtensionRegistry::toolbarItems() const {
    return collect(extensions_, QStringLiteral("toolbar"), [](const QVariantMap& package, const QVariantMap& e) {
        const QString command = e.value(QStringLiteral("command")).toString();
        return QVariantMap{{QStringLiteral("packageId"), package.value(QStringLiteral("id"))},
                           {QStringLiteral("packageName"), package.value(QStringLiteral("name"))},
                           {QStringLiteral("commandId"), command},
                           {QStringLiteral("title"), commandTitle(package, command)},
                           {QStringLiteral("icon"), e.value(QStringLiteral("icon"))},
                           {QStringLiteral("tooltip"), e.value(QStringLiteral("tooltip"))}};
    });
}

QVariantList ExtensionRegistry::contextMenuItems() const {
    return collect(extensions_, QStringLiteral("contextMenu"), [](const QVariantMap& package, const QVariantMap& e) {
        const QString command = e.value(QStringLiteral("command")).toString();
        return QVariantMap{{QStringLiteral("packageId"), package.value(QStringLiteral("id"))},
                           {QStringLiteral("commandId"), command},
                           {QStringLiteral("title"), commandTitle(package, command)},
                           {QStringLiteral("when"), e.value(QStringLiteral("when"))}};
    });
}

QVariantList ExtensionRegistry::panels() const {
    return collect(extensions_, QStringLiteral("panels"), [](const QVariantMap& package, const QVariantMap& e) {
        return QVariantMap{{QStringLiteral("packageId"), package.value(QStringLiteral("id"))},
                           {QStringLiteral("packageName"), package.value(QStringLiteral("name"))},
                           {QStringLiteral("panelId"), e.value(QStringLiteral("id"))},
                           {QStringLiteral("title"), e.value(QStringLiteral("title"))},
                           {QStringLiteral("icon"), e.value(QStringLiteral("icon"))}};
    });
}

QVariantList ExtensionRegistry::statusItems() const {
    return collect(extensions_, QStringLiteral("statusBar"), [this](const QVariantMap& package, const QVariantMap& e) {
        const QString packageId = package.value(QStringLiteral("id")).toString();
        const QString itemId = e.value(QStringLiteral("id")).toString();
        const auto it = statusText_.constFind(uiKey(packageId, itemId));
        return QVariantMap{{QStringLiteral("packageId"), packageId},
                           {QStringLiteral("itemId"), itemId},
                           {QStringLiteral("text"), it != statusText_.constEnd() ? *it : e.value(QStringLiteral("text"))},
                           {QStringLiteral("commandId"), e.value(QStringLiteral("command"))}};
    });
}

QVariantMap ExtensionRegistry::activePanel() const {
    for (const QVariant& entry : panels()) {
        const QVariantMap panel = entry.toMap();
        if (uiKey(panel.value(QStringLiteral("packageId")).toString(), panel.value(QStringLiteral("panelId")).toString())
            == activePanelKey_) {
            return panel;
        }
    }
    return {};
}

QVariantList ExtensionRegistry::activePanelContent() const {
    return panelContent_.value(activePanelKey_);
}

QVariantList ExtensionRegistry::panelContent(const QString& packageId, const QString& panelId) const {
    return panelContent_.value(uiKey(packageId, panelId));
}

bool ExtensionRegistry::isPanelOpen(const QString& packageId, const QString& panelId) const {
    return !activePanelKey_.isEmpty() && activePanelKey_ == uiKey(packageId, panelId);
}

bool ExtensionRegistry::openPanel(const QString& packageId, const QString& panelId) {
    if (!declares(runnablePackage(packageId), QStringLiteral("panels"), panelId)) {
        return false;
    }
    const QString key = uiKey(packageId, panelId);
    if (key != activePanelKey_) {
        activePanelKey_ = key;
        emit activePanelChanged();
        emit activePanelContentChanged();
    }
    return true;
}

void ExtensionRegistry::closePanel() {
    if (!activePanelKey_.isEmpty()) {
        activePanelKey_.clear();
        emit activePanelChanged();
        emit activePanelContentChanged();
    }
}

bool ExtensionRegistry::applyUiResult(const QString& packageId, const QJsonObject& payload) {
    const QVariantMap package = runnablePackage(packageId);
    const QString kind = payload.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("setStatus")) {
        const QString item = payload.value(QStringLiteral("item")).toString();
        if (!declares(package, QStringLiteral("statusBar"), item)) {
            return false;
        }
        statusText_.insert(uiKey(packageId, item), payload.value(QStringLiteral("text")).toString());
        emit statusItemsChanged();
        return true;
    }
    if (kind == QLatin1String("updatePanel")) {
        const QString panel = payload.value(QStringLiteral("panel")).toString();
        if (!declares(package, QStringLiteral("panels"), panel)) {
            return false;
        }
        const QString key = uiKey(packageId, panel);
        panelContent_.insert(key, payload.value(QStringLiteral("content")).toArray().toVariantList());
        if (key == activePanelKey_) {
            emit activePanelContentChanged();
        }
        return true;
    }
    return false;
}

void ExtensionRegistry::pruneUiState() {
    bool statusChanged = false;
    for (auto it = statusText_.begin(); it != statusText_.end();) {
        const int slash = it.key().indexOf(QLatin1Char('/'));
        if (!declares(runnablePackage(it.key().left(slash)), QStringLiteral("statusBar"), it.key().mid(slash + 1))) {
            it = statusText_.erase(it);
            statusChanged = true;
        } else {
            ++it;
        }
    }
    for (auto it = panelContent_.begin(); it != panelContent_.end();) {
        const int slash = it.key().indexOf(QLatin1Char('/'));
        if (!declares(runnablePackage(it.key().left(slash)), QStringLiteral("panels"), it.key().mid(slash + 1))) {
            it = panelContent_.erase(it);
        } else {
            ++it;
        }
    }
    if (!activePanelKey_.isEmpty()) {
        const int slash = activePanelKey_.indexOf(QLatin1Char('/'));
        if (!declares(runnablePackage(activePanelKey_.left(slash)), QStringLiteral("panels"),
                      activePanelKey_.mid(slash + 1))) {
            closePanel();
        }
    }
    if (statusChanged) {
        emit statusItemsChanged();
    }
}

QVariantList ExtensionRegistry::commandGroups() const {
    QVariantList groups;
    for (const QVariant& item : extensions_) {
        const QVariantMap package = item.toMap();
        if (!package.value(QStringLiteral("valid")).toBool()
            || !package.value(QStringLiteral("enabled")).toBool()) {
            continue;
        }
        QVariantList commands;
        for (const QVariant& c : package.value(QStringLiteral("commands")).toList()) {
            QVariantMap command = c.toMap();
            commands.append(QVariantMap{
                {QStringLiteral("packageId"), package.value(QStringLiteral("id"))},
                {QStringLiteral("commandId"), command.value(QStringLiteral("id"))},
                {QStringLiteral("title"), command.value(QStringLiteral("title"))},
                {QStringLiteral("capabilities"), command.value(QStringLiteral("capabilities"))}});
        }
        if (commands.isEmpty()) {
            continue;
        }
        groups.append(QVariantMap{{QStringLiteral("packageId"), package.value(QStringLiteral("id"))},
                                  {QStringLiteral("packageName"), package.value(QStringLiteral("name"))},
                                  {QStringLiteral("commands"), commands}});
    }
    return groups;
}

std::optional<extensions::CommandSpec> ExtensionRegistry::commandSpec(const QString& packageId,
                                                                      const QString& commandId) const {
    for (const QVariant& item : extensions_) {
        const QVariantMap package = item.toMap();
        if (package.value(QStringLiteral("id")).toString() != packageId) {
            continue;
        }
        if (!package.value(QStringLiteral("valid")).toBool()
            || !package.value(QStringLiteral("enabled")).toBool()) {
            return std::nullopt;
        }
        for (const QVariant& c : package.value(QStringLiteral("commands")).toList()) {
            const QVariantMap command = c.toMap();
            if (command.value(QStringLiteral("id")).toString() != commandId) {
                continue;
            }
            extensions::CommandSpec spec;
            spec.packageId = packageId;
            spec.packageName = package.value(QStringLiteral("name")).toString();
            spec.commandId = commandId;
            spec.title = command.value(QStringLiteral("title")).toString();
            spec.entry = package.value(QStringLiteral("entry")).toString();
            spec.folderPath = package.value(QStringLiteral("folderPath")).toString();
            spec.capabilities = command.value(QStringLiteral("capabilities")).toStringList();
            const QVariantMap contributes = package.value(QStringLiteral("contributes")).toMap();
            for (const QVariant& p : contributes.value(QStringLiteral("panels")).toList()) {
                spec.panelIds.append(p.toMap().value(QStringLiteral("id")).toString());
            }
            for (const QVariant& item : contributes.value(QStringLiteral("statusBar")).toList()) {
                spec.statusIds.append(item.toMap().value(QStringLiteral("id")).toString());
            }
            for (const QVariant& other : package.value(QStringLiteral("commands")).toList()) {
                spec.commandIds.append(other.toMap().value(QStringLiteral("id")).toString());
            }
#if defined(ZINC_HAS_EXTENSIONS)
            spec.runtime = extensions::parseSchemeRuntimeId(package.value(QStringLiteral("runtime")).toString())
                               .value_or(extensions::SchemeRuntimeKind::Biwa);
#endif
            return spec;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

QString ExtensionRegistry::readEntrySource(const extensions::CommandSpec& spec) {
    if (spec.folderPath.isEmpty() || spec.entry.isEmpty()) {
        return {};
    }
    QFile file(QDir(spec.folderPath).filePath(spec.entry));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.read(extensions::limits::kMaxSourceBytes + 1));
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
