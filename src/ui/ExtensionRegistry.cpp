#include "ui/ExtensionRegistry.hpp"

#include <QCoreApplication>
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
#include <functional>

#if defined(ZINC_HAS_EXTENSIONS)
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/ExtensionManifest.hpp"
#include "extensions/ExtensionScan.hpp"
#include "extensions/GambitDir.hpp"
#include "extensions/GambitInit.hpp"
#include "extensions/LanguageServiceManager.hpp"
#include "extensions/LanguageServices.hpp"
#include "extensions/PackageInstall.hpp"
#include "extensions/PackageTrust.hpp"
#include "extensions/ReplProviders.hpp"
#endif

#include "ui/SchemeReplController.hpp"

namespace zinc::ui {

namespace {

const QString kDisabledKey = QStringLiteral("extensions/disabled");  // i18n-ignore: settings key

QString settingsPath(const QString& directory) {
    return QDir(directory).filePath(QStringLiteral("extensions.ini"));  // i18n-ignore: file name
}

#if defined(ZINC_HAS_EXTENSIONS)
QString recordId(const QString& packageId, const QString& providerId) {
    return packageId + QLatin1Char('\x1f') + providerId;
}

QString trustName(extensions::TrustState state) {
    switch (state) {
    case extensions::TrustState::Trusted: return QStringLiteral("trusted");
    case extensions::TrustState::Changed: return QStringLiteral("changed");
    case extensions::TrustState::Unverifiable: return QStringLiteral("unverifiable");
    case extensions::TrustState::Untrusted: break;
    }
    return QStringLiteral("untrusted");
}

// What the registry knows about the packages on this device when it builds their entries.
struct TrustContext {
    const QHash<QString, QString>* records = nullptr;       // recordId -> trust key
    const QHash<QString, QString>* interpreters = nullptr;  // recordId -> chosen interpreter
    QString contentHash;                                     // of the package being listed
};

extensions::ReplHostSettings settingsFor(const QHash<QString, QString>& interpreters) {
    extensions::ReplHostSettings host;
    host.interpreterFor = [&interpreters](const extensions::ExternalBackend& b) {
        return interpreters.value(recordId(b.packageId, b.providerId));
    };
    return host;
}

// The provider descriptors of a package as listed (valid or not, enabled or not).
QVector<extensions::ReplProvider> providersOfEntry(const QVariantMap& package);

// {hasEntry, command, args, commandLine, needsInterpreter, interpreterFound, interpreterChosen,
// trust} of one launch (a provider's or a language service's).
QVariantMap launchInfoOf(const std::optional<extensions::ReplLaunchSpec>& launch, const QString& chosen,
                         const QString& recorded, const QString& contentHash,
                         const Result<extensions::ResolvedLaunch, extensions::ProviderAvailability>& resolved,
                         const std::function<QString(const extensions::ResolvedLaunch&)>& keyOf) {
    QVariantMap out{{QStringLiteral("hasEntry"), false},
                    {QStringLiteral("command"), QString()},
                    {QStringLiteral("args"), QStringList()},
                    {QStringLiteral("commandLine"), QString()},
                    {QStringLiteral("needsInterpreter"), false},
                    {QStringLiteral("interpreterFound"), QString()},
                    {QStringLiteral("interpreterChosen"), QString()},
                    {QStringLiteral("trust"), QStringLiteral("untrusted")}};
    if (!launch) {
        return out;
    }
    out.insert(QStringLiteral("hasEntry"), true);
    out.insert(QStringLiteral("command"), launch->command);
    out.insert(QStringLiteral("args"), launch->args);
    out.insert(QStringLiteral("commandLine"), (QStringList{launch->command} + launch->args).join(QLatin1Char(' ')));
    out.insert(QStringLiteral("needsInterpreter"), !extensions::isPackageRelativeCommand(launch->command));
    out.insert(QStringLiteral("interpreterChosen"), chosen);
    if (resolved.is_ok()) {
        if (!extensions::isPackageRelativeCommand(launch->command)) {
            out.insert(QStringLiteral("interpreterFound"), resolved.unwrap().program);
        }
        const QString key = contentHash.isEmpty() ? QString() : keyOf(resolved.unwrap());
        out.insert(QStringLiteral("trust"),
                   contentHash.isEmpty() ? QStringLiteral("unverifiable")
                                         : trustName(extensions::evaluateTrust(recorded, key)));
    } else if (resolved.unwrap_err().code == QLatin1String("not-found")
               || resolved.unwrap_err().code == QLatin1String("interpreter-invalid")) {
        out.insert(QStringLiteral("trust"), QStringLiteral("unresolved"));
    }
    return out;
}

QVariantMap launchInfo(const extensions::ReplProvider& provider, const TrustContext& ctx) {
    const extensions::ExternalBackend* backend = provider.external();
    if (!backend) {
        return launchInfoOf(std::nullopt, {}, {}, {},
                            Result<extensions::ResolvedLaunch, extensions::ProviderAvailability>::err(extensions::ProviderAvailability{}), {});
    }
    const QString id = recordId(backend->packageId, backend->providerId);
    const QString chosen = ctx.interpreters ? ctx.interpreters->value(id) : QString();
    const auto host = settingsFor(ctx.interpreters ? *ctx.interpreters : QHash<QString, QString>());
    return launchInfoOf(backend->launch, chosen, ctx.records ? ctx.records->value(id) : QString(), ctx.contentHash,
                        extensions::resolveExternalLaunch(*backend, host),
                        [&](const extensions::ResolvedLaunch& resolved) {
                            return extensions::trustKey(backend->packageId, ctx.contentHash,
                                                        extensions::launchIdentityOf(*backend, resolved));
                        });
}

QVariantMap serviceLaunchInfo(const extensions::LanguageServiceDef& def, const TrustContext& ctx) {
    const QString id = recordId(def.packageId, extensions::serviceRecordId(def.serviceId));
    const QString chosen = ctx.interpreters ? ctx.interpreters->value(id) : QString();
    return launchInfoOf(def.launch, chosen, ctx.records ? ctx.records->value(id) : QString(), ctx.contentHash,
                        extensions::resolveServiceLaunch(def, chosen),
                        [&](const extensions::ResolvedLaunch& resolved) {
                            return extensions::serviceTrustKey(def, ctx.contentHash, resolved);
                        });
}

QVariantMap toVariant(const extensions::ScannedExtension& scanned, bool enabled, const TrustContext& ctx) {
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
    QVariantList repls;
    QVariantList services;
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
        for (const auto& repl : m.contributes.repls) {
            QVariantMap entry;
            for (auto it = repl.entry.cbegin(); it != repl.entry.cend(); ++it) {
                entry.insert(it.key(), QVariantMap{{QStringLiteral("command"), it.value().command},
                                                   {QStringLiteral("args"), it.value().args}});
            }
            extensions::Manifest single;
            single.id = m.id;
            single.contributes.repls.append(repl);
            const auto providers = extensions::externalReplProviders(single, scanned.folderPath,
                                                                    extensions::currentPlatformKey());
            repls.append(QVariantMap{{QStringLiteral("id"), repl.id},
                                     {QStringLiteral("label"), repl.label},
                                     {QStringLiteral("description"), repl.description},
                                     {QStringLiteral("language"), repl.language},
                                     {QStringLiteral("protocol"), repl.protocol},
                                     {QStringLiteral("entry"), entry},
                                     {QStringLiteral("launch"), providers.isEmpty() ? QVariantMap() : launchInfo(providers.first(), ctx)}});
        }
        for (const auto& def : extensions::languageServicesOf(m, scanned.folderPath, extensions::currentPlatformKey())) {
            QVariantMap entryMap;
            for (const auto& svc : m.contributes.languageServices) {
                if (svc.id != def.serviceId) continue;
                for (auto it = svc.entry.cbegin(); it != svc.entry.cend(); ++it) {
                    entryMap.insert(it.key(), QVariantMap{{QStringLiteral("command"), it.value().command},
                                                          {QStringLiteral("args"), it.value().args}});
                }
            }
            services.append(QVariantMap{{QStringLiteral("id"), def.serviceId},
                                        {QStringLiteral("label"), def.label},
                                        {QStringLiteral("description"), def.description},
                                        {QStringLiteral("fences"), def.fences},
                                        {QStringLiteral("protocol"), def.protocol},
                                        {QStringLiteral("entry"), entryMap},
                                        {QStringLiteral("launch"), serviceLaunchInfo(def, ctx)}});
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
        {QStringLiteral("contentHash"), ctx.contentHash},
        {QStringLiteral("folderName"), scanned.folderName},
        {QStringLiteral("folderPath"), scanned.folderPath},
        {QStringLiteral("valid"), scanned.valid()},
        {QStringLiteral("enabled"), scanned.valid() && enabled},
        {QStringLiteral("commands"), commands},
        {QStringLiteral("contributes"), QVariantMap{{QStringLiteral("repls"), repls},
                                                    {QStringLiteral("languageServices"), services},
                                                    {QStringLiteral("toolbar"), toolbar},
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
    // A package that was replaced or removed must end the sessions of its providers, even when
    // no editor is open to notice.
    connect(this, &ExtensionRegistry::extensionsChanged, this,
            [this] { SchemeReplController::retireExternalSessions(this); });
#if defined(ZINC_HAS_EXTENSIONS)
    setupLanguageServices();
    // A crash during an install leaves a staging folder, or a version moved aside whose
    // replacement never arrived. Put the working version back before the first scan.
    if (!discoveryDisabled_ && !directory_.isEmpty()) {
        extensions::cleanupInstallLeftovers(directory_);
    }
#endif
    refreshGambitStatus();
    reload();
}

ExtensionRegistry::~ExtensionRegistry() {
#if defined(ZINC_HAS_EXTENSIONS)
    if (services_) {
        auto* manager = static_cast<extensions::LanguageServiceManager*>(services_);
        SchemeReplController::removeAssistSource(manager->assistSource());
    }
#endif
}

// ---- Language services (docs/language-service-protocol.md) -------------------------------------

namespace {
const QString kLanguageServicesKey = QStringLiteral("extensions/languageServicesEnabled");  // i18n-ignore: settings key
}

bool ExtensionRegistry::languageServicesEnabled() const {
    return QSettings().value(kLanguageServicesKey, true).toBool();
}

void ExtensionRegistry::setLanguageServicesEnabled(bool enabled) {
    if (languageServicesEnabled() == enabled) {
        return;
    }
    QSettings().setValue(kLanguageServicesKey, enabled);
#if defined(ZINC_HAS_EXTENSIONS)
    if (services_) {
        static_cast<extensions::LanguageServiceManager*>(services_)->reconcile();
    }
#endif
    emit languageServicesEnabledChanged();
    emit languageServiceStatusChanged();
}

QString ExtensionRegistry::serviceStateRoot() const {
    const QString overrideDir = qEnvironmentVariable("ZINC_EXTENSION_STATE_DIR");
    if (!overrideDir.isEmpty()) {
        return QDir(overrideDir).absolutePath();
    }
    const QDir dir(directory_);
    if (dir.dirName() == QLatin1String("extensions")) {
        return QDir::cleanPath(dir.filePath(QStringLiteral("../extension-state")));  // i18n-ignore: folder name
    }
    return QDir::cleanPath(directory_) + QStringLiteral(".state");  // i18n-ignore: folder name
}

QVariantMap ExtensionRegistry::languageServiceStatus(const QString& packageId, const QString& serviceId) const {
    QVariantMap out{{QStringLiteral("state"), QStringLiteral("stopped")},
                    {QStringLiteral("error"), QString()},
                    {QStringLiteral("stderr"), QString()},
                    {QStringLiteral("processId"), 0},
                    {QStringLiteral("startCount"), 0}};
#if defined(ZINC_HAS_EXTENSIONS)
    if (services_) {
        const auto status = static_cast<extensions::LanguageServiceManager*>(services_)->status(packageId, serviceId);
        out.insert(QStringLiteral("state"), status.state);
        out.insert(QStringLiteral("error"), status.error);
        out.insert(QStringLiteral("stderr"), status.stderrTail);
        out.insert(QStringLiteral("processId"), status.processId);
        out.insert(QStringLiteral("startCount"), status.startCount);
    }
#else
    Q_UNUSED(packageId);
    Q_UNUSED(serviceId);
#endif
    return out;
}

void ExtensionRegistry::retryLanguageService(const QString& packageId, const QString& serviceId) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (services_) {
        static_cast<extensions::LanguageServiceManager*>(services_)->retry(packageId, serviceId);
    }
#else
    Q_UNUSED(packageId);
    Q_UNUSED(serviceId);
#endif
}

int ExtensionRegistry::runningLanguageServiceCount() const {
#if defined(ZINC_HAS_EXTENSIONS)
    return services_ ? static_cast<extensions::LanguageServiceManager*>(services_)->aliveCount() : 0;
#else
    return 0;
#endif
}

QObject* ExtensionRegistry::languageServiceManager() const {
    return services_;
}

#if defined(ZINC_HAS_EXTENSIONS)
namespace {
extensions::Manifest manifestOfEntry(const QVariantMap& package);  // defined below
}

QVector<extensions::LanguageServiceDef> ExtensionRegistry::languageServiceDefs() const {
    QVector<extensions::LanguageServiceDef> out;
    for (const QVariant& item : extensions_) {
        const QVariantMap package = item.toMap();
        if (!package.value(QStringLiteral("valid")).toBool() || !package.value(QStringLiteral("enabled")).toBool()) {
            continue;
        }
        out += extensions::languageServicesOf(manifestOfEntry(package),
                                              package.value(QStringLiteral("folderPath")).toString(),
                                              extensions::currentPlatformKey());
    }
    return out;
}

void ExtensionRegistry::setupLanguageServices() {
    extensions::ServiceCatalog catalog;
    catalog.stateRoot = serviceStateRoot();
    catalog.allowed = [this] { return !discoveryDisabled_ && languageServicesEnabled(); };
    catalog.candidates = [this](bool fresh) {
        QVector<extensions::ServiceCandidate> out;
        for (const auto& def : languageServiceDefs()) {
            extensions::ServiceCandidate candidate;
            candidate.def = def;
            const QString recordName = extensions::serviceRecordId(def.serviceId);
            const QString id = recordId(def.packageId, recordName);
            const auto resolved = extensions::resolveServiceLaunch(def, interpreters_.value(id));
            if (resolved.is_ok()) {
                candidate.launch = resolved.unwrap();
            } else {
                candidate.launchProblem = resolved.unwrap_err().code;
            }
            QString hash;
            if (fresh) {
                if (auto h = extensions::packageContentHash(def.packageDir); h.is_ok()) {
                    hash = std::move(h).unwrap();
                }
            } else {
                hash = contentHashes_.value(def.packageId);
            }
            if (hash.isEmpty() || !candidate.launch) {
                candidate.trust = hash.isEmpty() ? extensions::TrustState::Unverifiable : extensions::TrustState::Untrusted;
            } else {
                candidate.trustKey = extensions::serviceTrustKey(def, hash, *candidate.launch);
                candidate.trust = extensions::evaluateTrust(trustRecords_.value(id), candidate.trustKey);
            }
            if (fresh && candidate.trust == extensions::TrustState::Trusted) {
                // `fresh` reads the records again: a trust revoked a moment ago must hold.
                const QString recorded = extensions::readTrustRecord(directory_, def.packageId, recordName);
                candidate.trust = extensions::evaluateTrust(recorded, candidate.trustKey);
            }
            out.append(candidate);
        }
        return out;
    };
    catalog.environment = [this] {
        extensions::GambitDirInputs in;
        in.envDir = qEnvironmentVariable("ZINC_GAMBIT_DIR");
        const QString helper = gambitHelperProgram_.isEmpty() ? QString() : QFileInfo(gambitHelperProgram_).absolutePath();
        in.appDir = helper.isEmpty() ? QCoreApplication::applicationDirPath() : helper;
#if defined(ZINC_GAMBIT_BUILD_DIR)
        in.buildDefault = QStringLiteral(ZINC_GAMBIT_BUILD_DIR);
#endif
        const QString noFallback = qEnvironmentVariable("ZINC_GAMBIT_NO_BUILD_FALLBACK");
        in.noBuildFallback = !noFallback.isEmpty() && noFallback != QLatin1String("0");
#if defined(Q_OS_MACOS)
        in.macBundleLayout = true;
#endif
        extensions::ServiceEnvironment env;
        const QString dir = extensions::resolveGambitDir(in);
        env.gambitDir = QFileInfo(dir).isDir() ? QFileInfo(dir).absoluteFilePath() : QString();
        env.gambitGsi = extensions::resolveGambitGsi(env.gambitDir, in.buildDefault, in.noBuildFallback);
        return env;
    };
    auto* manager = new extensions::LanguageServiceManager(std::move(catalog), this);
    services_ = manager;
    connect(manager, &extensions::LanguageServiceManager::statusChanged, this,
            &ExtensionRegistry::languageServiceStatusChanged);
    // Services of a package that was disabled, removed, replaced, or whose trust changed end here.
    connect(this, &ExtensionRegistry::extensionsChanged, manager, &extensions::LanguageServiceManager::reconcile);
    if (QCoreApplication::instance()) {
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, manager,
                &extensions::LanguageServiceManager::shutdownAll);
    }
    // The cell lifecycle: a released cell's doc is closed on every service.
    connect(&SchemeReplEvents::instance(), &SchemeReplEvents::assistDocReleased, manager,
            &extensions::LanguageServiceManager::closeDoc);
    SchemeReplController::addAssistSource(manager->assistSource());
}
#endif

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
    QHash<QString, QString> hashes;
    QHash<QString, QString> records;
    QHash<QString, QString> interpreters;
    if (!discoveryDisabled_) {
        const QStringList disabled = disabledIds();
        for (const auto& scanned : extensions::scanExtensionsDirectory(directory_)) {
            const bool enabled = !scanned.manifest || !disabled.contains(scanned.manifest->id);
            QString hash;
            if (scanned.manifest && (!scanned.manifest->contributes.repls.isEmpty()
                                     || !scanned.manifest->contributes.languageServices.isEmpty())) {
                // Reads the files, never runs them; bounded by the package limits.
                if (auto h = extensions::packageContentHash(scanned.folderPath); h.is_ok()) {
                    hash = std::move(h).unwrap();
                }
                hashes.insert(scanned.manifest->id, hash);
                for (const auto& repl : scanned.manifest->contributes.repls) {
                    const QString id = recordId(scanned.manifest->id, repl.id);
                    records.insert(id, extensions::readTrustRecord(directory_, scanned.manifest->id, repl.id));
                    interpreters.insert(id, extensions::readInterpreter(directory_, scanned.manifest->id, repl.id));
                }
                for (const auto& service : scanned.manifest->contributes.languageServices) {
                    const QString recordName = extensions::serviceRecordId(service.id);
                    const QString id = recordId(scanned.manifest->id, recordName);
                    records.insert(id, extensions::readTrustRecord(directory_, scanned.manifest->id, recordName));
                    interpreters.insert(id, extensions::readInterpreter(directory_, scanned.manifest->id, recordName));
                }
            }
            TrustContext ctx;
            ctx.records = &records;
            ctx.interpreters = &interpreters;
            ctx.contentHash = hash;
            next.append(toVariant(scanned, enabled, ctx));
        }
    }
    contentHashes_ = hashes;
    trustRecords_ = records;
    interpreters_ = interpreters;
    watchDirectory();
#endif
    if (next != extensions_) {
        extensions_ = next;
        emit extensionsChanged();
    }
}

#if defined(ZINC_HAS_EXTENSIONS)
namespace {

// The manifest facts the provider descriptors and the preview need, rebuilt from a listed entry.
extensions::Manifest manifestOfEntry(const QVariantMap& package) {
    extensions::Manifest manifest;
    manifest.id = package.value(QStringLiteral("id")).toString();
    manifest.name = package.value(QStringLiteral("name")).toString();
    manifest.version = package.value(QStringLiteral("version")).toString();
    manifest.description = package.value(QStringLiteral("description")).toString();
    for (const QVariant& c : package.value(QStringLiteral("commands")).toList()) {
        extensions::ManifestCommand command;
        command.id = c.toMap().value(QStringLiteral("id")).toString();
        manifest.commands.append(command);
    }
    for (const QVariant& r : package.value(QStringLiteral("contributes")).toMap().value(QStringLiteral("repls")).toList()) {
        const QVariantMap map = r.toMap();
        extensions::ReplContribution repl;
        repl.id = map.value(QStringLiteral("id")).toString();
        repl.label = map.value(QStringLiteral("label")).toString();
        repl.description = map.value(QStringLiteral("description")).toString();
        repl.language = map.value(QStringLiteral("language")).toString();
        repl.protocol = map.value(QStringLiteral("protocol")).toInt();
        const QVariantMap entry = map.value(QStringLiteral("entry")).toMap();
        for (auto it = entry.cbegin(); it != entry.cend(); ++it) {
            repl.entry.insert(it.key(), extensions::ReplLaunchSpec{
                it.value().toMap().value(QStringLiteral("command")).toString(),
                it.value().toMap().value(QStringLiteral("args")).toStringList()});
        }
        manifest.contributes.repls.append(repl);
    }
    for (const QVariant& r : package.value(QStringLiteral("contributes")).toMap().value(QStringLiteral("languageServices")).toList()) {
        const QVariantMap map = r.toMap();
        extensions::LanguageServiceContribution service;
        service.id = map.value(QStringLiteral("id")).toString();
        service.label = map.value(QStringLiteral("label")).toString();
        service.description = map.value(QStringLiteral("description")).toString();
        service.fences = map.value(QStringLiteral("fences")).toStringList();
        service.protocol = map.value(QStringLiteral("protocol")).toInt();
        const QVariantMap entry = map.value(QStringLiteral("entry")).toMap();
        for (auto it = entry.cbegin(); it != entry.cend(); ++it) {
            service.entry.insert(it.key(), extensions::ReplLaunchSpec{
                it.value().toMap().value(QStringLiteral("command")).toString(),
                it.value().toMap().value(QStringLiteral("args")).toStringList()});
        }
        manifest.contributes.languageServices.append(service);
    }
    return manifest;
}

QVector<extensions::ReplProvider> providersOfEntry(const QVariantMap& package) {
    return extensions::externalReplProviders(manifestOfEntry(package),
                                             package.value(QStringLiteral("folderPath")).toString(),
                                             extensions::currentPlatformKey());
}

}  // namespace

QVector<extensions::ReplProvider> ExtensionRegistry::replProviders() const {
    QVector<extensions::ReplProvider> out;
    for (const QVariant& item : extensions_) {
        const QVariantMap package = item.toMap();
        if (!package.value(QStringLiteral("valid")).toBool() || !package.value(QStringLiteral("enabled")).toBool()) {
            continue;
        }
        out += providersOfEntry(package);
    }
    return out;
}

void ExtensionRegistry::applyExternalHostSettings(extensions::ReplHostSettings& host, bool fresh) const {
    host.interpreterFor = [this](const extensions::ExternalBackend& b) {
        return interpreters_.value(recordId(b.packageId, b.providerId));
    };
    host.externalTrust = [this, fresh](const extensions::ExternalBackend& b, const extensions::ResolvedLaunch& l) {
        QString hash;
        if (fresh) {
            if (auto h = extensions::packageContentHash(b.packageDir); h.is_ok()) {
                hash = std::move(h).unwrap();
            }
        } else {
            hash = contentHashes_.value(b.packageId);
        }
        if (hash.isEmpty()) {
            return extensions::TrustState::Unverifiable;
        }
        return extensions::evaluateTrust(
            trustRecords_.value(recordId(b.packageId, b.providerId)),
            extensions::trustKey(b.packageId, hash, extensions::launchIdentityOf(b, l)));
    };
}

QString ExtensionRegistry::externalLaunchKey(const extensions::ExternalBackend& backend,
                                             const extensions::ResolvedLaunch& launch, bool fresh) const {
    QString hash;
    if (fresh) {
        if (auto h = extensions::packageContentHash(backend.packageDir); h.is_ok()) {
            hash = std::move(h).unwrap();
        }
    } else {
        hash = contentHashes_.value(backend.packageId);
    }
    return hash.isEmpty() ? QString()
                          : extensions::trustKey(backend.packageId, hash, extensions::launchIdentityOf(backend, launch));
}
#endif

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

// ---- Install, trust and remove ---------------------------------------------------------------

namespace {

[[maybe_unused]] QString localPathOf(const QString& pathOrUrl) {
    const QUrl url(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

[[maybe_unused]] QVariantMap failure(const QString& code, const QString& text, const QString& path = {}) {
    return QVariantMap{{QStringLiteral("ok"), false},
                       {QStringLiteral("errorCode"), code},
                       {QStringLiteral("error"), text},
                       {QStringLiteral("errorPath"), path}};
}

QVariantMap success() {
    return QVariantMap{{QStringLiteral("ok"), true}};
}

}  // namespace

#if defined(ZINC_HAS_EXTENSIONS)
namespace {

QString installErrorText(const extensions::PackageError& e) {
    const QString code = e.code;
    if (code == QLatin1String("not-a-folder")) return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "That is not a folder.");
    if (code == QLatin1String("symlink"))
        return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "A package cannot contain links (%1).").arg(e.path);
    if (code == QLatin1String("special-file"))
        return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "A package can only contain regular files and folders (%1).").arg(e.path);
    if (code == QLatin1String("too-many-files"))
        return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "The folder has too many files to be an extension.");
    if (code == QLatin1String("too-large") || code == QLatin1String("file-too-large"))
        return e.path.isEmpty() ? QCoreApplication::translate("zinc::ui::ExtensionRegistry", "The folder is too large to be an extension.")
                                : QCoreApplication::translate("zinc::ui::ExtensionRegistry", "%1 is too large for an extension.").arg(e.path);
    if (code == QLatin1String("invalid-package")) {
        return e.path.isEmpty() ? QCoreApplication::translate("zinc::ui::ExtensionRegistry", "Not a valid extension: %1").arg(e.message)
                                : QCoreApplication::translate("zinc::ui::ExtensionRegistry", "Not a valid extension: %1 (%2)").arg(e.message, e.path);
    }
    if (code == QLatin1String("no-platform-entry"))
        return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "This extension has nothing that runs on this system.");
    if (code == QLatin1String("folder-conflict"))
        return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "The extensions folder already has a folder with this extension's name that holds something else.");
    if (code == QLatin1String("switch-failed"))
        return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "The extension could not be put in place. The installed version was left as it was.");
    return QCoreApplication::translate("zinc::ui::ExtensionRegistry", "The folder could not be copied.");
}

QVariantMap previewToVariant(const extensions::PackagePreview& preview, const QHash<QString, QString>& interpreters,
                             bool replaces, const QString& replacedVersion) {
    QVariantList providers;
    for (const auto& p : preview.providers) {
        QString found = p.interpreterFound;
        const QString chosen = interpreters.value(recordId(preview.id, p.providerId));
        if (!chosen.isEmpty()) {
            found = extensions::isUsableInterpreter(chosen) ? chosen : QString();
        }
        providers.append(QVariantMap{
            {QStringLiteral("providerId"), p.providerId},
            {QStringLiteral("label"), p.label},
            {QStringLiteral("command"), p.command},
            {QStringLiteral("args"), p.args},
            {QStringLiteral("commandLine"), (QStringList{p.command} + p.args).join(QLatin1Char(' '))},
            {QStringLiteral("hasEntry"), p.hasEntry},
            {QStringLiteral("needsInterpreter"), p.needsInterpreter},
            {QStringLiteral("interpreterFound"), found},
            {QStringLiteral("interpreterChosen"), chosen},
        });
    }
    QVariantList services;
    for (const auto& p : preview.services) {
        QString found = p.interpreterFound;
        const QString chosen = interpreters.value(recordId(preview.id, extensions::serviceRecordId(p.providerId)));
        if (!chosen.isEmpty()) {
            found = extensions::isUsableInterpreter(chosen) ? chosen : QString();
        }
        services.append(QVariantMap{
            {QStringLiteral("serviceId"), p.providerId},
            {QStringLiteral("label"), p.label},
            {QStringLiteral("fences"), p.fences},
            {QStringLiteral("command"), p.command},
            {QStringLiteral("args"), p.args},
            {QStringLiteral("commandLine"), (QStringList{p.command} + p.args).join(QLatin1Char(' '))},
            {QStringLiteral("hasEntry"), p.hasEntry},
            {QStringLiteral("needsInterpreter"), p.needsInterpreter},
            {QStringLiteral("interpreterFound"), found},
            {QStringLiteral("interpreterChosen"), chosen},
        });
    }
    return QVariantMap{{QStringLiteral("id"), preview.id},
                       {QStringLiteral("name"), preview.name},
                       {QStringLiteral("version"), preview.version},
                       {QStringLiteral("description"), preview.description},
                       {QStringLiteral("commandCount"), preview.commandCount},
                       {QStringLiteral("replaces"), replaces},
                       {QStringLiteral("replacedVersion"), replacedVersion},
                       {QStringLiteral("providers"), providers},
                       {QStringLiteral("services"), services}};
}

// Records trust in `hash` and each provider's launch as it resolves now. False when a provider
// with a launch cannot be resolved, or the package declares none.
bool recordTrustFor(const QString& directory, const QVariantMap& package, const QString& hash,
                    const QHash<QString, QString>& interpreters) {
    if (hash.isEmpty()) {
        return false;
    }
    const auto host = settingsFor(interpreters);
    QList<QPair<QString, QString>> keys;  // providerId -> key
    for (const auto& provider : providersOfEntry(package)) {
        const auto* backend = provider.external();
        if (!backend || !backend->launch) {
            continue;
        }
        const auto resolved = extensions::resolveExternalLaunch(*backend, host);
        if (resolved.is_err()) {
            return false;
        }
        keys.append({backend->providerId,
                     extensions::trustKey(backend->packageId, hash,
                                          extensions::launchIdentityOf(*backend, resolved.unwrap()))});
    }
    const auto manifest = manifestOfEntry(package);
    for (const auto& def : extensions::languageServicesOf(manifest, package.value(QStringLiteral("folderPath")).toString(),
                                                          extensions::currentPlatformKey())) {
        if (!def.launch) {
            continue;
        }
        const QString recordName = extensions::serviceRecordId(def.serviceId);
        const auto resolved = extensions::resolveServiceLaunch(
            def, interpreters.value(recordId(def.packageId, recordName)));
        if (resolved.is_err()) {
            return false;
        }
        keys.append({recordName, extensions::serviceTrustKey(def, hash, resolved.unwrap())});
    }
    if (keys.isEmpty()) {
        return false;
    }
    const QString id = package.value(QStringLiteral("id")).toString();
    for (const auto& [providerId, key] : keys) {
        extensions::writeTrustRecord(directory, id, providerId, key);
    }
    return true;
}

}  // namespace
#endif

QVariantMap ExtensionRegistry::prepareInstall(const QString& folder) {
#if defined(ZINC_HAS_EXTENSIONS)
    cancelInstall();
    if (discoveryDisabled_) {
        return failure(QStringLiteral("disabled"),
                       tr("Extensions are turned off for this session (ZINC_DISABLE_EXTENSIONS is set)."));
    }
    auto staged = extensions::stagePackage(localPathOf(folder), directory_, extensions::currentPlatformKey(),
                                           [](const QString& program) {
                                               return QStandardPaths::findExecutable(program);
                                           });
    if (staged.is_err()) {
        const auto e = staged.unwrap_err();
        return failure(e.code, installErrorText(e), e.path);
    }
    const extensions::StagedPackage s = std::move(staged).unwrap();
    pendingInstall_ = QVariantMap{{QStringLiteral("stagingPath"), s.stagingPath},
                                  {QStringLiteral("targetPath"), s.targetPath},
                                  {QStringLiteral("id"), s.manifest.id},
                                  {QStringLiteral("hash"), s.contentHash},
                                  {QStringLiteral("replaced"), s.replacedFolders}};
    QVariantMap out = success();
    out.insert(QStringLiteral("preview"), previewToVariant(s.preview, interpreters_, !s.replacedFolders.isEmpty(),
                                                           s.replacedVersion));
    return out;
#else
    Q_UNUSED(folder);
    return failure(QStringLiteral("unavailable"), tr("Extensions are not available in this version of Zinc."));
#endif
}

bool ExtensionRegistry::installPending() const {
    return !pendingInstall_.isEmpty();
}

void ExtensionRegistry::cancelInstall() {
#if defined(ZINC_HAS_EXTENSIONS)
    if (!pendingInstall_.isEmpty()) {
        extensions::StagedPackage staged;
        staged.stagingPath = pendingInstall_.value(QStringLiteral("stagingPath")).toString();
        extensions::discardStaged(staged);
    }
#endif
    pendingInstall_.clear();
}

QVariantMap ExtensionRegistry::confirmInstall() {
#if defined(ZINC_HAS_EXTENSIONS)
    if (pendingInstall_.isEmpty()) {
        return failure(QStringLiteral("nothing-staged"), tr("There is no extension waiting to be installed."));
    }
    extensions::StagedPackage staged;
    staged.extensionsDir = directory_;
    staged.stagingPath = pendingInstall_.value(QStringLiteral("stagingPath")).toString();
    staged.targetPath = pendingInstall_.value(QStringLiteral("targetPath")).toString();
    staged.manifest.id = pendingInstall_.value(QStringLiteral("id")).toString();
    staged.replacedFolders = pendingInstall_.value(QStringLiteral("replaced")).toStringList();
    const QString hash = pendingInstall_.value(QStringLiteral("hash")).toString();
    pendingInstall_.clear();

    const auto live = extensions::activateStaged(staged);
    if (live.is_err()) {
        extensions::discardStaged(staged);
        const auto e = live.unwrap_err();
        return failure(e.code, installErrorText(e));
    }
    const QString id = staged.manifest.id;
    // The user confirmed exactly what was previewed: those files, launched as they resolve now.
    // Re-check the installed files against the previewed hash before recording anything.
    QStringList disabled = disabledIds();
    if (disabled.removeAll(id) > 0) {
        writeDisabledIds(disabled);
    }
    extensions::clearTrustRecords(directory_, id);  // an update starts from the user's explicit yes
    reload();
    QVariantMap package;
    for (const QVariant& item : std::as_const(extensions_)) {
        if (item.toMap().value(QStringLiteral("id")).toString() == id) {
            package = item.toMap();
        }
    }
    bool trusted = false;
    if (!package.isEmpty()) {
        const auto installedHash = extensions::packageContentHash(live.unwrap());
        trusted = installedHash.is_ok() && installedHash.unwrap() == hash
            && recordTrustFor(directory_, package, hash, interpreters_);
        reload();
    }
    QVariantMap out = success();
    out.insert(QStringLiteral("id"), id);
    out.insert(QStringLiteral("trusted"), trusted);
    return out;
#else
    return failure(QStringLiteral("unavailable"), tr("Extensions are not available in this version of Zinc."));
#endif
}

QVariantMap ExtensionRegistry::describeExtension(const QString& id) const {
#if defined(ZINC_HAS_EXTENSIONS)
    for (const QVariant& item : extensions_) {
        const QVariantMap package = item.toMap();
        if (package.value(QStringLiteral("id")).toString() != id || !package.value(QStringLiteral("valid")).toBool()) {
            continue;
        }
        const extensions::Manifest manifest = manifestOfEntry(package);
        return previewToVariant(extensions::previewPackage(manifest, extensions::currentPlatformKey(),
                                                           [](const QString& program) {
                                                               return QStandardPaths::findExecutable(program);
                                                           }),
                                interpreters_, false, QString());
    }
#else
    Q_UNUSED(id);
#endif
    return {};
}

bool ExtensionRegistry::trustExtension(const QString& id) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (discoveryDisabled_) {
        return false;
    }
    for (const QVariant& item : std::as_const(extensions_)) {
        const QVariantMap package = item.toMap();
        if (package.value(QStringLiteral("id")).toString() != id || !package.value(QStringLiteral("valid")).toBool()) {
            continue;
        }
        const auto hash = extensions::packageContentHash(package.value(QStringLiteral("folderPath")).toString());
        if (hash.is_err() || !recordTrustFor(directory_, package, hash.unwrap(), interpreters_)) {
            return false;
        }
        QStringList disabled = disabledIds();
        if (disabled.removeAll(id) > 0) {
            writeDisabledIds(disabled);
        }
        reload();
        return true;
    }
#else
    Q_UNUSED(id);
#endif
    return false;
}

bool ExtensionRegistry::removeExtension(const QString& folderName) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (discoveryDisabled_ || folderName.isEmpty()) {
        return false;
    }
    for (const QVariant& item : std::as_const(extensions_)) {
        const QVariantMap package = item.toMap();
        if (package.value(QStringLiteral("folderName")).toString() != folderName) {
            continue;
        }
        if (extensions::removeInstalledPackage(directory_, package.value(QStringLiteral("folderPath")).toString())) {
            return false;
        }
        const QString id = package.value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) {
            extensions::clearPackageRecords(directory_, id);
            extensions::removeServiceState(serviceStateRoot(), id);
            QStringList disabled = disabledIds();
            if (disabled.removeAll(id) > 0) {
                writeDisabledIds(disabled);
            }
        }
        reload();
        return true;
    }
#else
    Q_UNUSED(folderName);
#endif
    return false;
}

bool ExtensionRegistry::setInterpreter(const QString& packageId, const QString& providerId,
                                       const QString& pathOrUrl) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (discoveryDisabled_ || packageId.isEmpty() || providerId.isEmpty()) {
        return false;
    }
    const QString path = localPathOf(pathOrUrl);
    if (!path.isEmpty() && !extensions::isUsableInterpreter(path)) {
        return false;
    }
    const bool known = std::any_of(extensions_.cbegin(), extensions_.cend(), [&](const QVariant& item) {
        const QVariantMap package = item.toMap();
        if (package.value(QStringLiteral("id")).toString() != packageId) return false;
        for (const QVariant& r : package.value(QStringLiteral("contributes")).toMap().value(QStringLiteral("repls")).toList()) {
            if (r.toMap().value(QStringLiteral("id")).toString() == providerId) return true;
        }
        for (const QVariant& r : package.value(QStringLiteral("contributes")).toMap().value(QStringLiteral("languageServices")).toList()) {
            if (extensions::serviceRecordId(r.toMap().value(QStringLiteral("id")).toString()) == providerId) return true;
        }
        return false;
    });
    if (!known) {
        return false;
    }
    extensions::writeInterpreter(directory_, packageId, providerId, path);
    reload();
    return true;
#else
    Q_UNUSED(packageId);
    Q_UNUSED(providerId);
    Q_UNUSED(pathOrUrl);
    return false;
#endif
}

QString ExtensionRegistry::interpreter(const QString& packageId, const QString& providerId) const {
    return interpreters_.value(packageId + QLatin1Char('\x1f') + providerId);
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
