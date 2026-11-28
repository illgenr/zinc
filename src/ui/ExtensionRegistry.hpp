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

    QString gambitHelperProgram_;
    bool gambitAvailable_ = false;
    bool gitFound_ = false;
    std::function<bool(const QUrl&)> urlOpener_;
    QString directory_;
    bool discoveryDisabled_ = false;
    QVariantList extensions_;
    QHash<QString, QString> statusText_;          // "packageId/itemId" -> text
    QHash<QString, QVariantList> panelContent_;   // "packageId/panelId" -> elements
    QString activePanelKey_;                      // "packageId/panelId" or empty
    QFileSystemWatcher* watcher_ = nullptr;
    QTimer* reloadTimer_ = nullptr;
};

}  // namespace zinc::ui
