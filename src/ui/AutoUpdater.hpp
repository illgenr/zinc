#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <QJSEngine>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QUrl>

#include <memory>

#include "ui/UpdateInstall.hpp"

class QNetworkReply;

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
// User-facing text for a Play in-app update failure. playErrorCode is the
// InstallException error code (0 when there is none); playMessage is Play's own text.
[[nodiscard]] QString androidUpdateErrorMessage(int playErrorCode, const QString& playMessage);

class AutoUpdater : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY updateStateChanged)
    Q_PROPERTY(QString downloadUrl READ downloadUrl NOTIFY updateStateChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY updateStateChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY updateStateChanged)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY updateStateChanged)
    Q_PROPERTY(bool supported READ supported CONSTANT)
    // True when this copy can replace itself (installer build on Windows, AppImage on Linux,
    // app bundle in a writable folder on macOS). Otherwise "Update" opens the download page.
    Q_PROPERTY(bool canInstall READ canInstall CONSTANT)
    // "ask" (default), "automatic" or "manual"; stored in QSettings updates/install_mode.
    Q_PROPERTY(QString installMode READ installMode WRITE setInstallMode NOTIFY installModeChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY updateStateChanged)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY downloadProgressChanged)
    // A verified update is downloaded; it is installed when Zinc quits (restartNow() also relaunches).
    Q_PROPERTY(bool readyToInstall READ readyToInstall NOTIFY updateStateChanged)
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
    bool canInstall() const;
    QString installMode() const;
    void setInstallMode(const QString& mode);
    bool downloading() const;
    double downloadProgress() const;
    bool readyToInstall() const;

    // A manual check always runs; the automatic one is skipped in "manual" mode.
    Q_INVOKABLE void checkForUpdates(bool manual);
    // Downloads and verifies the update (canInstall), or opens its download page.
    Q_INVOKABLE void downloadAndInstall();
    Q_INVOKABLE void askLater();
    Q_INVOKABLE void ignoreLatestVersion();
    // Answer to autoUpdatePromptRequested(). Yes installs this update; with dontAskAgain the
    // mode becomes "automatic". No skips this version; with dontAskAgain the mode becomes "manual".
    Q_INVOKABLE void answerAutoUpdatePrompt(bool install, bool dontAskAgain);
    // Asks the UI to close Zinc (restartRequested), then installs and relaunches on quit.
    Q_INVOKABLE void restartNow();

    // Starts the detached install helper when a verified update is waiting. Runs on aboutToQuit.
    void applyPendingUpdate();

signals:
    void updateStateChanged();
    void installModeChanged();
    void downloadProgressChanged();
    void updateCheckCompleted(bool manual);
    // An update is available: the manual check result, or a copy that cannot install itself.
    void updateReady(bool manual);
    // The automatic check found a new version in "ask" mode.
    void autoUpdatePromptRequested();
    // The update is downloaded and verified; tell the user Zinc will restart.
    void updateDownloaded();
    // The user chose to restart now; the UI should close the app normally.
    void restartRequested();
    // A download the user asked for failed.
    void updateInstallFailed(const QString& message);

private:
    void finishCheck(bool manual, const UpdateCandidate& candidate, const QString& error);
    void handleAutomaticAction(update::AutomaticAction action);
    void beginDownload(bool interactive);
    void downloadPackage(const QString& expectedSha256);
    void failDownload(const QString& message);
    QString updatesDirectory() const;

#ifdef Q_OS_ANDROID
private slots:
    void handleAndroidCheckResult(bool available, int versionCode, int errorCode, const QString& error);
    void handleAndroidFlowError(int errorCode, const QString& error);
#endif

private:
    QNetworkAccessManager network_;
    QString latestVersion_;
    QString updateIdentifier_;
    QUrl downloadUrl_;
    QString errorString_;
    bool checking_ = false;
    update::InstallTarget installTarget_;
    bool downloading_ = false;
    bool interactiveDownload_ = false;
    double downloadProgress_ = 0.0;
    QPointer<QNetworkReply> downloadReply_;
    std::unique_ptr<QFile> downloadFile_;
    QCryptographicHash downloadHash_{QCryptographicHash::Sha256};
    QString packagePath_;
    QString packageVersion_;
    bool relaunchAfterInstall_ = false;
    bool helperStarted_ = false;
#ifdef Q_OS_ANDROID
    bool androidUpdateAvailable_ = false;
    bool manualCheck_ = false;
#endif
};

} // namespace zinc::ui
