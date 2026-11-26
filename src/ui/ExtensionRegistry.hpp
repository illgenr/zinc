#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QVariantList>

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

public:
    explicit ExtensionRegistry(const QString& directory, QObject* parent = nullptr);
    ~ExtensionRegistry() override;

    static ExtensionRegistry* create(QQmlEngine* engine, QJSEngine*);
    static QString defaultDirectory();

    bool available() const;
    bool discoveryDisabled() const { return discoveryDisabled_; }
    QString directory() const { return directory_; }
    QVariantList extensions() const { return extensions_; }

    Q_INVOKABLE void reload();
    // Only valid packages can be enabled. Returns false when nothing changed.
    Q_INVOKABLE bool setExtensionEnabled(const QString& id, bool enabled);
    Q_INVOKABLE bool isExtensionEnabled(const QString& id) const;
    // Creates the folder if needed and opens it in the file manager.
    Q_INVOKABLE bool openDirectory();

signals:
    void extensionsChanged();
    void extensionEnabledChanged(const QString& id, bool enabled);

private:
    QStringList disabledIds() const;
    void writeDisabledIds(const QStringList& ids);
    void watchDirectory();

    QString directory_;
    bool discoveryDisabled_ = false;
    QVariantList extensions_;
    QFileSystemWatcher* watcher_ = nullptr;
    QTimer* reloadTimer_ = nullptr;
};

}  // namespace zinc::ui
