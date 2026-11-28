#pragma once

#include "extensions/CommandRun.hpp"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QUrl>
#include <functional>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <optional>

#if defined(ZINC_HAS_EXTENSIONS)
#include "extensions/LanguageServices.hpp"
#include "extensions/ReplProviders.hpp"
#endif

class QFileSystemWatcher;
class QTimer;

namespace zinc::ui {

/**
 * Installed desktop extensions, for Settings > Extensions (and later the Extensions menu).
 *
 * Lists the packages in the profile's extensions folder (ZINC_EXTENSIONS_DIR, else
 * <AppLocalDataLocation>/extensions) from their manifests alone; it never runs extension code.
 * Enablement is stored beside the packages in extensions.ini, on this device only: it never
 * syncs. Packages are enabled until switched off. ZINC_DISABLE_EXTENSIONS=1 skips discovery
 * (recovery switch).
 *
 * Builds without ZINC_HAS_EXTENSIONS (Android, iOS, -DZINC_EXTENSIONS=OFF) get a stub with
 * available == false and no packages.
 */
class ExtensionRegistry : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool discoveryDisabled READ discoveryDisabled CONSTANT)
    Q_PROPERTY(QString directory READ directory CONSTANT)
    // [{id, name, version, description, folderName, folderPath, valid, enabled,
    //   commands: [{id, title, capabilities: [..]}], issues: [{code, path, message}]}]
    Q_PROPERTY(QVariantList extensions READ extensions NOTIFY extensionsChanged)
    // Runnable commands for menus, from metadata only (never runs extension code): one group per
    // enabled, valid package that has commands, in package order:
    // [{packageId, packageName, commands: [{packageId, commandId, title, capabilities}]}]
    Q_PROPERTY(QVariantList commandGroups READ commandGroups NOTIFY extensionsChanged)
    // Declarative UI contributions of enabled, valid packages ("contributes" in manifest.json),
    // from metadata only (never runs extension code). Icons are already resolved to the text to
    // draw ("" = none).
    //   toolbarItems:     [{packageId, packageName, commandId, title, icon, tooltip}]
    //   contextMenuItems: [{packageId, commandId, title, when}]   when: "selection" | "always"
    //   panels:           [{packageId, packageName, panelId, title, icon}]
    //   statusItems:      [{packageId, itemId, text, commandId}]  text: the latest setStatus
    //                     text of this session, else the manifest's initial text
    Q_PROPERTY(QVariantList toolbarItems READ toolbarItems NOTIFY extensionsChanged)
    Q_PROPERTY(QVariantList contextMenuItems READ contextMenuItems NOTIFY extensionsChanged)
    Q_PROPERTY(QVariantList panels READ panels NOTIFY extensionsChanged)
    Q_PROPERTY(QVariantList statusItems READ statusItems NOTIFY statusItemsChanged)
    // The panel shown in the side pane ({packageId, packageName, panelId, title, icon}), or {}.
    // Session state only: never saved or synced; closed when its package is disabled or removed.
    Q_PROPERTY(QVariantMap activePanel READ activePanel NOTIFY activePanelChanged)
    // Elements of the active panel as last set by updatePanel (validated plain data): [{type, ...}]
    Q_PROPERTY(QVariantList activePanelContent READ activePanelContent NOTIFY activePanelContentChanged)
    // Gambit Scheme section (shown only when gambitAvailable): helper beside zinc, init file, Git.
    Q_PROPERTY(bool gambitAvailable READ gambitAvailable NOTIFY gambitStatusChanged)
    // Empty when ZINC_GAMBIT_NO_INIT disables the init file.
    Q_PROPERTY(QString gambitInitPath READ gambitInitPath NOTIFY gambitStatusChanged)
    Q_PROPERTY(bool gambitInitExists READ gambitInitExists NOTIFY gambitStatusChanged)
    Q_PROPERTY(bool gitFound READ gitFound NOTIFY gambitStatusChanged)
    // Evaluation limit of Gambit cells in ms; 0 = no limit. Shared with live SchemeReplControllers.
    Q_PROPERTY(int gambitTimeoutMs READ gambitTimeoutMs WRITE setGambitTimeoutMs
                   NOTIFY gambitTimeoutMsChanged)
    // Settings switch for language services (QSettings extensions/languageServicesEnabled, default
    // true). Off: no service starts and running ones stop.
    Q_PROPERTY(bool languageServicesEnabled READ languageServicesEnabled WRITE setLanguageServicesEnabled
                   NOTIFY languageServicesEnabledChanged)

public:
    explicit ExtensionRegistry(const QString& directory, QObject* parent = nullptr);
    ~ExtensionRegistry() override;

    static ExtensionRegistry* create(QQmlEngine* engine, QJSEngine*);
    static QString defaultDirectory();

    bool available() const;
    bool discoveryDisabled() const { return discoveryDisabled_; }
    QString directory() const { return directory_; }
    QVariantList extensions() const { return extensions_; }

    QVariantList commandGroups() const;
#if defined(ZINC_HAS_EXTENSIONS)
    // The external REPL providers (manifest "contributes.repls") of enabled, valid packages, in
    // package order, from metadata only: nothing is started. Follows extensionsChanged.
    QVector<zinc::extensions::ReplProvider> replProviders() const;
#endif
#if defined(ZINC_HAS_EXTENSIONS)
    // Language services (docs/language-service-protocol.md): services of enabled, valid packages,
    // from metadata only.
    QVector<zinc::extensions::LanguageServiceDef> languageServiceDefs() const;
#endif
    bool languageServicesEnabled() const;
    void setLanguageServicesEnabled(bool enabled);
    // {state: stopped|starting|running|failed, error, stderr, processId, startCount} of one
    // service; follows languageServiceStatusChanged.
    Q_INVOKABLE QVariantMap languageServiceStatus(const QString& packageId, const QString& serviceId) const;
    // Clears a failed service so the next query starts it again.
    Q_INVOKABLE void retryLanguageService(const QString& packageId, const QString& serviceId);
    // Services whose process is alive (tests).
    int runningLanguageServiceCount() const;
    // The device-local folder holding every service's state (ZINC_EXTENSION_STATE_DIR overrides it).
    QString serviceStateRoot() const;
    // The manager (a zinc::extensions::LanguageServiceManager), for tests; null without extensions.
    QObject* languageServiceManager() const;
    // The command `commandId` of package `packageId`, when that package is valid and enabled.
    std::optional<zinc::extensions::CommandSpec> commandSpec(const QString& packageId,
                                                             const QString& commandId) const;
    QVariantList toolbarItems() const;
    QVariantList contextMenuItems() const;
    QVariantList panels() const;
    QVariantList statusItems() const;
    QVariantMap activePanel() const;
    QVariantList activePanelContent() const;
    Q_INVOKABLE QVariantList panelContent(const QString& packageId, const QString& panelId) const;
    Q_INVOKABLE bool openPanel(const QString& packageId, const QString& panelId);
    Q_INVOKABLE void closePanel();
    Q_INVOKABLE bool isPanelOpen(const QString& packageId, const QString& panelId) const;
    // Applies a validated updatePanel or setStatus result of `packageId` (the controller has
    // checked its capability). False, with no change, for an item the package did not declare
    // or a package that is not enabled.
    bool applyUiResult(const QString& packageId, const QJsonObject& payload);

    // Entry source of an installed package's command, read at run time (empty on failure).
    static QString readEntrySource(const zinc::extensions::CommandSpec& spec);

    // ---- Install, trust and remove (desktop; plan/language-providers.md, milestone 3) ----------
    //
    // Install from folder is two steps so the user sees what will run before anything is live.
    // prepareInstall() copies the folder's regular files into a hidden staging folder inside the
    // extensions folder, validates the staged copy and returns
    //   {ok, error, errorCode, errorPath, preview}
    // with preview = {id, name, version, description, commandCount, replaces, replacedVersion,
    // providers: [{providerId, label, command, args, commandLine, hasEntry, needsInterpreter,
    // interpreterFound, interpreterChosen}]}. confirmInstall() switches it live (the previous
    // version of the package, if any, is replaced atomically and survives a failure), records
    // the user's trust in exactly those files and launches, and enables the package; it returns
    // {ok, error, errorCode}. cancelInstall() discards the staged copy. `folder` is a path or a
    // file:// URL. Nothing here runs package code.
    Q_INVOKABLE QVariantMap prepareInstall(const QString& folder);
    Q_INVOKABLE QVariantMap confirmInstall();
    Q_INVOKABLE void cancelInstall();
    Q_INVOKABLE bool installPending() const;
    // The same preview for an installed package (the review before "Trust and enable").
    Q_INVOKABLE QVariantMap describeExtension(const QString& id) const;
    // Records trust in the installed files and the launches as they resolve now, for every
    // provider of the package, and enables it. False when a launch does not resolve (no
    // interpreter) or the files cannot be hashed.
    Q_INVOKABLE bool trustExtension(const QString& id);
    // Deletes the package folder `folderName`, drops its trust records and interpreter choices
    // and enables nothing; sessions of its providers end through extensionsChanged.
    Q_INVOKABLE bool removeExtension(const QString& folderName);
    // The interpreter chosen for a provider (a path or file:// URL; empty clears it). Only an
    // executable file is accepted. Changing it invalidates the provider's trust.
    Q_INVOKABLE bool setInterpreter(const QString& packageId, const QString& providerId,
                                    const QString& pathOrUrl);
    Q_INVOKABLE QString interpreter(const QString& packageId, const QString& providerId) const;
#if defined(ZINC_HAS_EXTENSIONS)
    // Fills the trust and interpreter hooks of `host` from this registry's records. `fresh`
    // hashes the package files now (use it before launching); otherwise the hash from the last
    // scan serves (menus and bindings).
    void applyExternalHostSettings(zinc::extensions::ReplHostSettings& host, bool fresh) const;
    // The trust key (PackageTrust.hpp) of a provider as installed and launched now; empty when
    // the package cannot be hashed. A running session remembers it and ends when it changes.
    QString externalLaunchKey(const zinc::extensions::ExternalBackend& backend,
                              const zinc::extensions::ResolvedLaunch& launch, bool fresh) const;
#endif

    Q_INVOKABLE void reload();
    // Only valid packages can be enabled. Returns false when nothing changed.
    Q_INVOKABLE bool setExtensionEnabled(const QString& id, bool enabled);
    Q_INVOKABLE bool isExtensionEnabled(const QString& id) const;
    // Creates the folder if needed and opens it in the file manager.
    Q_INVOKABLE bool openDirectory();

    bool gambitAvailable() const;
    QString gambitInitPath() const;
    bool gambitInitExists() const;
    bool gitFound() const;
    int gambitTimeoutMs() const;
    void setGambitTimeoutMs(int ms);
    // Text of a new init file (stored data, English).
    static QString gambitInitTemplate();
    // Re-checks the helper, init file and Git (PATH is read at call time).
    Q_INVOKABLE void refreshGambitStatus();
    // Creates the init file (and its folder) with the template when missing, then opens it.
    // Returns false when init is disabled or the file cannot be created or opened.
    Q_INVOKABLE bool openGambitInit();
    Q_INVOKABLE bool showGambitInitFolder();
    // Tests: stand-in for the Gambit helper path, and for QDesktopServices::openUrl.
    void setGambitHelperProgram(const QString& program);
    void setUrlOpener(std::function<bool(const QUrl&)> opener) { urlOpener_ = std::move(opener); }

signals:
    void languageServicesEnabledChanged();
    void languageServiceStatusChanged();
    void statusItemsChanged();
    void activePanelChanged();
    void activePanelContentChanged();
    void gambitStatusChanged();
    void gambitTimeoutMsChanged();
    void extensionsChanged();
    void extensionEnabledChanged(const QString& id, bool enabled);

private:
    // The enabled, valid package `packageId` as listed, or an empty map.
    QVariantMap runnablePackage(const QString& packageId) const;
    // Drops session UI state (status text, panel content, the open panel) that no enabled package
    // declares any more; emits the matching change signals.
    void pruneUiState();
    QStringList disabledIds() const;
    void writeDisabledIds(const QStringList& ids);
    void watchDirectory();

    bool openUrl(const QUrl& url) const;
    void setupLanguageServices();
    QObject* services_ = nullptr;  // a zinc::extensions::LanguageServiceManager, child of this

    QString gambitHelperProgram_;
    bool gambitAvailable_ = false;
    bool gitFound_ = false;
    std::function<bool(const QUrl&)> urlOpener_;
    QString directory_;
    bool discoveryDisabled_ = false;
    // Device-local trust data of the packages listed by the last reload (extensions.ini); plain
    // Qt types so the layout is the same whatever ZINC_HAS_EXTENSIONS says.
    QHash<QString, QString> contentHashes_;   // packageId -> content hash ("" = not hashable)
    QHash<QString, QString> trustRecords_;    // "packageId\x1fproviderId" -> recorded trust key
    QHash<QString, QString> interpreters_;    // "packageId\x1fproviderId" -> chosen interpreter
    QVariantMap pendingInstall_;              // the staged install awaiting confirmation
    QVariantList extensions_;
    QHash<QString, QString> statusText_;          // "packageId/itemId" -> text
    QHash<QString, QVariantList> panelContent_;   // "packageId/panelId" -> elements
    QString activePanelKey_;                      // "packageId/panelId" or empty
    QFileSystemWatcher* watcher_ = nullptr;
    QTimer* reloadTimer_ = nullptr;
};

}  // namespace zinc::ui
