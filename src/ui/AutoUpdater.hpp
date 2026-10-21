#pragma once

#include <QJSEngine>
#include <QNetworkAccessManager>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QUrl>

namespace zinc::ui {

struct UpdateCandidate {
    QString version;
    QUrl downloadUrl;
};

[[nodiscard]] int compareVersions(const QString& left, const QString& right);
[[nodiscard]] bool shouldOfferUpdate(bool available,
                                     const QString& candidateIdentifier,
                                     const QString& ignoredIdentifier,
                                     bool manual);
[[nodiscard]] UpdateCandidate selectDesktopUpdateCandidate(const QString& html,
                                                           const QUrl& baseUrl,
                                                           const QString& platformKey);
[[nodiscard]] QString currentDesktopPlatformKey();

class AutoUpdater : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY updateStateChanged)
    Q_PROPERTY(QString downloadUrl READ downloadUrl NOTIFY updateStateChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY updateStateChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY updateStateChanged)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY updateStateChanged)
    Q_PROPERTY(bool supported READ supported CONSTANT)
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit AutoUpdater(QObject* parent = nullptr);

    static AutoUpdater* create(QQmlEngine* engine, QJSEngine*);

    QString currentVersion() const;
    QString latestVersion() const;
    QString downloadUrl() const;
    QString errorString() const;
    bool checking() const;
    bool updateAvailable() const;
    bool supported() const;

    Q_INVOKABLE void checkForUpdates(bool manual);
    Q_INVOKABLE void downloadAndInstall();
    Q_INVOKABLE void askLater();
    Q_INVOKABLE void ignoreLatestVersion();

signals:
    void updateStateChanged();
    void updateCheckCompleted(bool manual);
    void updateReady(bool manual);

private:
    void finishCheck(bool manual, const UpdateCandidate& candidate, const QString& error);

#ifdef Q_OS_ANDROID
private slots:
    void handleAndroidCheckResult(bool available, int versionCode, const QString& error);
    void handleAndroidFlowError(const QString& error);
#endif

private:
    QNetworkAccessManager network_;
    QString latestVersion_;
    QString updateIdentifier_;
    QUrl downloadUrl_;
    QString errorString_;
    bool checking_ = false;
#ifdef Q_OS_ANDROID
    bool androidUpdateAvailable_ = false;
    bool manualCheck_ = false;
#endif
};

} // namespace zinc::ui
