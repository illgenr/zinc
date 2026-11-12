#include "ui/AutoUpdater.hpp"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QMetaObject>
#include <QPointer>
#include <QtCore/qnativeinterface.h>
#endif

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace zinc::ui {

namespace {

constexpr auto downloadPageUrl = "https://zincnotes.com/download/desktop/";
constexpr auto ignoredVersionKey = "updates/ignored_version";
constexpr auto installModeSettingsKey = "updates/install_mode";

#ifdef Q_OS_ANDROID
QPointer<AutoUpdater> androidAutoUpdater;

QString android_update_identifier(int versionCode) {
    return QStringLiteral("android:%1").arg(versionCode);
}

void invoke_android_callback(const char* method, int errorCode, const QString& error) {
    if (!androidAutoUpdater) {
        return;
    }
    QMetaObject::invokeMethod(androidAutoUpdater, method, Qt::QueuedConnection,
                              Q_ARG(int, errorCode), Q_ARG(QString, error));
}
#endif

// ZINC_UPDATE_PAGE_URL points the check at another download page (staging, tests).
QUrl download_page_url() {
    const QString overridden = qEnvironmentVariable("ZINC_UPDATE_PAGE_URL");
    return QUrl(overridden.isEmpty() ? QString::fromLatin1(downloadPageUrl) : overridden);
}

QString normalized_version(QString version) {
    version = version.trimmed();
    if (version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        version.remove(0, 1);
    }
    return version;
}

QList<int> version_parts(const QString& version) {
    QList<int> parts;
    const auto tokens = normalized_version(version).split(QLatin1Char('.'));
    for (const auto& token : tokens) {
        bool ok = false;
        const int value = token.toInt(&ok);
        parts.append(ok ? value : 0);
    }
    return parts;
}

bool asset_matches_platform(const QString& fileName, const QString& platformKey) {
    const QString lower = fileName.toLower();
    if (platformKey == QLatin1String("linux")) {
        return lower.endsWith(QLatin1String(".appimage"));
    }
    if (platformKey == QLatin1String("macos")) {
        return lower.endsWith(QLatin1String(".dmg"))
            || lower.contains(QLatin1String("-mac"))
            || lower.contains(QLatin1String("macos"));
    }
    if (platformKey == QLatin1String("windows")) {
        return lower.endsWith(QLatin1String(".exe")) || lower.endsWith(QLatin1String(".msi"));
    }
    return false;
}

} // namespace

int compareVersions(const QString& left, const QString& right) {
    const auto leftParts = version_parts(left);
    const auto rightParts = version_parts(right);
    const int count = std::max(leftParts.size(), rightParts.size());
    for (int i = 0; i < count; ++i) {
        const int leftPart = i < leftParts.size() ? leftParts.at(i) : 0;
        const int rightPart = i < rightParts.size() ? rightParts.at(i) : 0;
        if (leftPart < rightPart) return -1;
        if (leftPart > rightPart) return 1;
    }
    return 0;
}

bool shouldOfferUpdate(bool available,
                       const QString& candidateIdentifier,
                       const QString& ignoredIdentifier,
                       bool manual) {
    return available && (manual || candidateIdentifier != ignoredIdentifier);
}

UpdateCandidate selectDesktopUpdateCandidate(const QString& html,
                                             const QUrl& baseUrl,
                                             const QString& platformKey) {
    UpdateCandidate best;
    const QRegularExpression hrefPattern(
        QStringLiteral("href=[\"']([^\"']*/release/v([0-9]+(?:\\.[0-9]+){1,3})/([^\"']+))[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    auto match = hrefPattern.globalMatch(html);
    while (match.hasNext()) {
        const auto item = match.next();
        const QString href = item.captured(1);
        const QString version = item.captured(2);
        const QString fileName = item.captured(3);
        if (!asset_matches_platform(fileName, platformKey)) {
            continue;
        }
        if (best.version.isEmpty() || compareVersions(best.version, version) < 0) {
            best.version = normalized_version(version);
            best.downloadUrl = baseUrl.resolved(QUrl(href));
        }
    }
    return best;
}


QString androidUpdateErrorMessage(int playErrorCode, const QString& playMessage) {
    // com.google.android.play.core.install.model.InstallErrorCode
    constexpr int errorPlayStoreNotFound = -9;
    constexpr int errorAppNotOwned = -10;
    switch (playErrorCode) {
    case errorAppNotOwned:
        return AutoUpdater::tr("This copy of Zinc was not installed from Google Play (for example, "
                               "a debug or sideloaded build), so it cannot check for updates.");
    case errorPlayStoreNotFound:
        return AutoUpdater::tr("Google Play is not available on this device, so Zinc cannot check "
                               "for updates.");
    case 0:
        return playMessage;
    default:
        return playMessage.isEmpty()
            ? AutoUpdater::tr("Google Play could not check for updates.")
            : playMessage;
    }
}

QString currentDesktopPlatformKey() {
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    return QStringLiteral("linux");
#else
    return {};
#endif
}

AutoUpdater::AutoUpdater(QObject* parent)
    : QObject(parent) {
#ifdef Q_OS_ANDROID
    androidAutoUpdater = this;
#else
    installTarget_ = update::detectInstallTarget(currentDesktopPlatformKey(),
                                                 QCoreApplication::applicationFilePath(),
                                                 qEnvironmentVariable("APPIMAGE"));
    if (auto* app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, &AutoUpdater::applyPendingUpdate);
    }
#endif
}

AutoUpdater* AutoUpdater::create(QQmlEngine* engine, QJSEngine*) {
    static AutoUpdater instance;
    if (engine) {
        QQmlEngine::setObjectOwnership(&instance, QQmlEngine::CppOwnership);
    }
    return &instance;
}

QString AutoUpdater::currentVersion() const {
    const QString appVersion = QCoreApplication::applicationVersion().trimmed();
    return appVersion.isEmpty() ? QStringLiteral(ZINC_APP_VERSION) : appVersion;
}

QString AutoUpdater::latestVersion() const {
    return latestVersion_;
}

QString AutoUpdater::downloadUrl() const {
    return downloadUrl_.toString();
}

QString AutoUpdater::errorString() const {
    return errorString_;
}

bool AutoUpdater::checking() const {
    return checking_;
}

bool AutoUpdater::updateAvailable() const {
#ifdef Q_OS_ANDROID
    return androidUpdateAvailable_;
#else
    return compareVersions(currentVersion(), latestVersion_) < 0 && downloadUrl_.isValid();
#endif
}

bool AutoUpdater::supported() const {
#ifdef Q_OS_ANDROID
    return true;
#else
    return !currentDesktopPlatformKey().isEmpty();
#endif
}

bool AutoUpdater::canInstall() const {
    return installTarget_.kind != update::InstallKind::None;
}

QString AutoUpdater::installMode() const {
    const auto stored = QSettings().value(QString::fromLatin1(installModeSettingsKey)).toString();
    return update::installModeKey(update::parseInstallMode(stored));
}

void AutoUpdater::setInstallMode(const QString& mode) {
    const QString normalized = update::installModeKey(update::parseInstallMode(mode));
    if (normalized == installMode()) {
        return;
    }
    QSettings().setValue(QString::fromLatin1(installModeSettingsKey), normalized);
    emit installModeChanged();
}

bool AutoUpdater::downloading() const {
    return downloading_;
}

double AutoUpdater::downloadProgress() const {
    return downloadProgress_;
}

bool AutoUpdater::readyToInstall() const {
    return !packagePath_.isEmpty();
}

void AutoUpdater::checkForUpdates(bool manual) {
    if (checking_) {
        return;
    }
    if (!manual && update::parseInstallMode(installMode()) == update::InstallMode::Manual) {
        return;
    }
    if (!supported()) {
        finishCheck(manual, {}, tr("Update checks are not available on this platform yet."));
        return;
    }

    checking_ = true;
    errorString_.clear();
    emit updateStateChanged();

#ifdef Q_OS_ANDROID
    manualCheck_ = manual;
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        handleAndroidCheckResult(false, 0, 0, tr("Android activity is unavailable."));
        return;
    }
    QJniObject::callStaticMethod<void>(
        "com/zincnotes/zinc/InAppUpdateBridge",
        "checkForUpdate",
        "(Landroid/app/Activity;)V",
        activity.object());
    return;
#endif

    const QUrl pageUrl = download_page_url();
    auto* reply = network_.get(QNetworkRequest(pageUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply, manual, pageUrl]() {
        const auto cleanup = qScopeGuard([reply]() { reply->deleteLater(); });
        if (reply->error() != QNetworkReply::NoError) {
            finishCheck(manual, {}, reply->errorString());
            return;
        }
        const QString html = QString::fromUtf8(reply->readAll());
        const auto candidate = selectDesktopUpdateCandidate(
            html,
            pageUrl,
            currentDesktopPlatformKey());
        finishCheck(manual, candidate, candidate.version.isEmpty()
            ? tr("No desktop download was found for this platform.")
            : QString());
    });
}

void AutoUpdater::downloadAndInstall() {
#ifdef Q_OS_ANDROID
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        handleAndroidFlowError(0, tr("Android activity is unavailable."));
        return;
    }
    QJniObject::callStaticMethod<void>(
        "com/zincnotes/zinc/InAppUpdateBridge",
        "startUpdate",
        "(Landroid/app/Activity;)V",
        activity.object());
#else
    if (!downloadUrl_.isValid()) {
        return;
    }
    if (canInstall()) {
        beginDownload(true);
    } else {
        QDesktopServices::openUrl(downloadUrl_);
    }
#endif
}

void AutoUpdater::askLater() {
}

void AutoUpdater::ignoreLatestVersion() {
    if (!updateIdentifier_.isEmpty()) {
        QSettings().setValue(QString::fromLatin1(ignoredVersionKey), updateIdentifier_);
    }
}

void AutoUpdater::answerAutoUpdatePrompt(bool install, bool dontAskAgain) {
    if (install) {
        if (dontAskAgain) {
            setInstallMode(update::installModeKey(update::InstallMode::Automatic));
        }
        beginDownload(true);
        return;
    }
    ignoreLatestVersion();
    if (dontAskAgain) {
        setInstallMode(update::installModeKey(update::InstallMode::Manual));
    }
}

void AutoUpdater::restartNow() {
    if (!readyToInstall()) {
        return;
    }
    relaunchAfterInstall_ = true;
    emit restartRequested();
}

void AutoUpdater::finishCheck(bool manual, const UpdateCandidate& candidate, const QString& error) {
    latestVersion_ = candidate.version;
    updateIdentifier_ = latestVersion_;
    downloadUrl_ = candidate.downloadUrl;
    errorString_ = error;
    checking_ = false;
    emit updateStateChanged();
    emit updateCheckCompleted(manual);

    const QString ignoredVersion = QSettings().value(QString::fromLatin1(ignoredVersionKey)).toString();
    if (manual) {
        if (shouldOfferUpdate(updateAvailable(), updateIdentifier_, ignoredVersion, manual)) {
            emit updateReady(manual);
        }
        return;
    }
    handleAutomaticAction(update::automaticAction(update::parseInstallMode(installMode()),
                                                  updateAvailable(),
                                                  canInstall(),
                                                  updateIdentifier_ == ignoredVersion));
}

void AutoUpdater::handleAutomaticAction(update::AutomaticAction action) {
    switch (action) {
    case update::AutomaticAction::None:
        break;
    case update::AutomaticAction::Notify:
        emit updateReady(false);
        break;
    case update::AutomaticAction::Prompt:
        emit autoUpdatePromptRequested();
        break;
    case update::AutomaticAction::Install:
        beginDownload(false);
        break;
    }
}

QString AutoUpdater::updatesDirectory() const {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("updates"));
}

// Fetches SHA256SUMS from the release directory first, so nothing unverifiable is downloaded.
void AutoUpdater::beginDownload(bool interactive) {
    if (!canInstall() || !downloadUrl_.isValid()) {
        return;
    }
    if (readyToInstall() && packageVersion_ == latestVersion_) {
        emit updateDownloaded();
        return;
    }
    if (downloading_) {
        interactiveDownload_ = interactiveDownload_ || interactive;
        return;
    }
    packagePath_.clear();
    packageVersion_.clear();
    downloading_ = true;
    interactiveDownload_ = interactive;
    downloadProgress_ = 0.0;
    errorString_.clear();
    emit updateStateChanged();
    emit downloadProgressChanged();

    const QString fileName = downloadUrl_.fileName();
    const QUrl sumsUrl = downloadUrl_.resolved(QUrl(QStringLiteral("SHA256SUMS"))); // i18n-ignore: release file name
    auto* reply = network_.get(QNetworkRequest(sumsUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply, fileName]() {
        const auto cleanup = qScopeGuard([reply]() { reply->deleteLater(); });
        if (reply->error() != QNetworkReply::NoError) {
            failDownload(tr("Could not download the update checksums: %1").arg(reply->errorString()));
            return;
        }
        const QString expected = update::sha256ForFile(QString::fromUtf8(reply->readAll()), fileName);
        if (fileName.isEmpty() || expected.isEmpty()) {
            failDownload(tr("The update could not be verified because no checksum was published for %1.")
                             .arg(fileName));
            return;
        }
        downloadPackage(expected);
    });
}

void AutoUpdater::downloadPackage(const QString& expectedSha256) {
    const QDir dir(updatesDirectory());
    if (!QDir().mkpath(dir.absolutePath())) {
        failDownload(tr("Could not create the update folder %1.").arg(QDir::toNativeSeparators(dir.absolutePath())));
        return;
    }
    // Drop packages left over from earlier downloads.
    const auto leftovers = dir.entryList(QDir::Files);
    for (const auto& name : leftovers) {
        QFile::remove(dir.filePath(name));
    }

    const QString finalPath = dir.filePath(downloadUrl_.fileName());
    downloadFile_ = std::make_unique<QFile>(finalPath + QStringLiteral(".part"));
    if (!downloadFile_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        failDownload(tr("Could not save the update: %1").arg(downloadFile_->errorString()));
        return;
    }
    downloadHash_.reset();

    auto* reply = network_.get(QNetworkRequest(downloadUrl_));
    downloadReply_ = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        const QByteArray chunk = reply->readAll();
        downloadHash_.addData(chunk);
        if (!downloadFile_ || downloadFile_->write(chunk) != chunk.size()) {
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        downloadProgress_ = total > 0 ? static_cast<double>(received) / static_cast<double>(total) : 0.0;
        emit downloadProgressChanged();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, finalPath, expectedSha256]() {
        const auto cleanup = qScopeGuard([reply]() { reply->deleteLater(); });
        const QByteArray rest = reply->readAll();
        downloadHash_.addData(rest);
        const bool written = downloadFile_ && downloadFile_->write(rest) == rest.size() && downloadFile_->flush();
        const QString writeError = downloadFile_ ? downloadFile_->errorString() : QString();
        if (downloadFile_) {
            downloadFile_->close();
        }
        if (reply->error() != QNetworkReply::NoError || !written) {
            failDownload(reply->error() != QNetworkReply::NoError
                             ? tr("Could not download the update: %1").arg(reply->errorString())
                             : tr("Could not save the update: %1").arg(writeError));
            return;
        }
        if (QString::fromLatin1(downloadHash_.result().toHex()) != expectedSha256) {
            failDownload(tr("The downloaded update did not match its published checksum, so it was discarded."));
            return;
        }
        QFile::remove(finalPath);
        if (!downloadFile_->rename(finalPath)) {
            failDownload(tr("Could not save the update: %1").arg(downloadFile_->errorString()));
            return;
        }
        downloadFile_.reset();
        packagePath_ = finalPath;
        packageVersion_ = latestVersion_;
        downloading_ = false;
        downloadProgress_ = 1.0;
        emit downloadProgressChanged();
        emit updateStateChanged();
        emit updateDownloaded();
    });
}

void AutoUpdater::failDownload(const QString& message) {
    if (downloadFile_) {
        downloadFile_->close();
        downloadFile_->remove();
        downloadFile_.reset();
    }
    qWarning("AutoUpdater: %s", qUtf8Printable(message));
    downloading_ = false;
    downloadProgress_ = 0.0;
    errorString_ = message;
    emit downloadProgressChanged();
    emit updateStateChanged();
    if (interactiveDownload_) {
        emit updateInstallFailed(message);
    }
}

void AutoUpdater::applyPendingUpdate() {
#if QT_CONFIG(process)
    if (helperStarted_ || !readyToInstall() || !QFileInfo::exists(packagePath_)) {
        return;
    }
    const QDir dir(updatesDirectory());
    const QString resource = update::helperScriptResource(installTarget_.kind);
    const QString scriptPath = dir.filePath(QFileInfo(resource).fileName());
    QFile::remove(scriptPath);
    if (resource.isEmpty() || !QFile::copy(resource, scriptPath)) {
        qWarning("AutoUpdater: could not extract the update helper to %s", qUtf8Printable(scriptPath));
        return;
    }
    QFile::setPermissions(scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    const auto command = update::applyHelperCommand(installTarget_, scriptPath, packagePath_,
                                                    QCoreApplication::applicationPid(),
                                                    relaunchAfterInstall_,
                                                    dir.filePath(QStringLiteral("update.log")));
    QProcess helper;
    helper.setProgram(command.program);
    helper.setArguments(command.arguments);
    helper.setWorkingDirectory(dir.absolutePath());
    // The environment is inherited unchanged; see applyHelperCommand for the AppImage case.
#ifdef Q_OS_WIN
    helper.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags &= ~static_cast<DWORD>(CREATE_NEW_CONSOLE);
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    helperStarted_ = helper.startDetached();
    if (!helperStarted_) {
        qWarning("AutoUpdater: could not start the update helper %s", qUtf8Printable(command.program));
    }
#endif // QT_CONFIG(process): no QProcess on iOS, which updates through the App Store.
}

#ifdef Q_OS_ANDROID
void AutoUpdater::handleAndroidCheckResult(bool available, int versionCode, int errorCode,
                                           const QString& error) {
    androidUpdateAvailable_ = available;
    latestVersion_ = versionCode > 0 ? QString::number(versionCode) : QString();
    updateIdentifier_ = versionCode > 0 ? android_update_identifier(versionCode) : QString();
    downloadUrl_.clear();
    errorString_ = androidUpdateErrorMessage(errorCode, error);
    checking_ = false;
    emit updateStateChanged();
    emit updateCheckCompleted(manualCheck_);

    const QString ignoredVersion = QSettings().value(QString::fromLatin1(ignoredVersionKey)).toString();
    if (shouldOfferUpdate(updateAvailable(), updateIdentifier_, ignoredVersion, manualCheck_)) {
        emit updateReady(manualCheck_);
    }
}

void AutoUpdater::handleAndroidFlowError(int errorCode, const QString& error) {
    errorString_ = androidUpdateErrorMessage(errorCode, error);
    emit updateStateChanged();
    emit updateCheckCompleted(true);
}
#endif

} // namespace zinc::ui

#ifdef Q_OS_ANDROID
extern "C" JNIEXPORT void JNICALL
Java_com_zincnotes_zinc_InAppUpdateBridge_nativeOnUpdateCheckResult(
    JNIEnv*, jclass, jboolean available, jint versionCode, jint errorCode, jstring error) {
    if (!zinc::ui::androidAutoUpdater) {
        return;
    }
    const QString errorString = error ? QJniObject(error).toString() : QString();
    QMetaObject::invokeMethod(
        zinc::ui::androidAutoUpdater,
        "handleAndroidCheckResult",
        Qt::QueuedConnection,
        Q_ARG(bool, available == JNI_TRUE),
        Q_ARG(int, static_cast<int>(versionCode)),
        Q_ARG(int, static_cast<int>(errorCode)),
        Q_ARG(QString, errorString));
}

extern "C" JNIEXPORT void JNICALL
Java_com_zincnotes_zinc_InAppUpdateBridge_nativeOnUpdateFlowError(
    JNIEnv*, jclass, jint errorCode, jstring error) {
    const QString errorString = error ? QJniObject(error).toString() : QString();
    zinc::ui::invoke_android_callback("handleAndroidFlowError", static_cast<int>(errorCode),
                                      errorString);
}
#endif
