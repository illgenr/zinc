#include "ui/AutoUpdater.hpp"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>

#include <algorithm>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QMetaObject>
#include <QPointer>
#include <QtCore/qnativeinterface.h>
#endif

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace zinc::ui {

namespace {

constexpr auto downloadPageUrl = "https://zincnotes.com/download/desktop/";
constexpr auto ignoredVersionKey = "updates/ignored_version";

#ifdef Q_OS_ANDROID
QPointer<AutoUpdater> androidAutoUpdater;

QString android_update_identifier(int versionCode) {
    return QStringLiteral("android:%1").arg(versionCode);
}

void invoke_android_callback(const char* method, const QString& error) {
    if (!androidAutoUpdater) {
        return;
    }
    QMetaObject::invokeMethod(androidAutoUpdater, method, Qt::QueuedConnection,
                              Q_ARG(QString, error));
}
#endif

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
        return lower.contains(QLatin1String("-mac")) || lower.contains(QLatin1String("macos"));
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

void AutoUpdater::checkForUpdates(bool manual) {
    if (checking_) {
        return;
    }
    if (!supported()) {
        finishCheck(manual, {}, QStringLiteral("Update checks are not available on this platform yet."));
        return;
    }

    checking_ = true;
    errorString_.clear();
    emit updateStateChanged();

#ifdef Q_OS_ANDROID
    manualCheck_ = manual;
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        handleAndroidCheckResult(false, 0, QStringLiteral("Android activity is unavailable."));
        return;
    }
    QJniObject::callStaticMethod<void>(
        "com/zincnotes/zinc/InAppUpdateBridge",
        "checkForUpdate",
        "(Landroid/app/Activity;)V",
        activity.object());
    return;
#endif

    auto* reply = network_.get(QNetworkRequest(QUrl(QString::fromLatin1(downloadPageUrl))));
    connect(reply, &QNetworkReply::finished, this, [this, reply, manual]() {
        const auto cleanup = qScopeGuard([reply]() { reply->deleteLater(); });
        if (reply->error() != QNetworkReply::NoError) {
            finishCheck(manual, {}, reply->errorString());
            return;
        }
        const QString html = QString::fromUtf8(reply->readAll());
        const auto candidate = selectDesktopUpdateCandidate(
            html,
            QUrl(QString::fromLatin1(downloadPageUrl)),
            currentDesktopPlatformKey());
        finishCheck(manual, candidate, candidate.version.isEmpty()
            ? QStringLiteral("No desktop download was found for this platform.")
            : QString());
    });
}

void AutoUpdater::downloadAndInstall() {
#ifdef Q_OS_ANDROID
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        handleAndroidFlowError(QStringLiteral("Android activity is unavailable."));
        return;
    }
    QJniObject::callStaticMethod<void>(
        "com/zincnotes/zinc/InAppUpdateBridge",
        "startUpdate",
        "(Landroid/app/Activity;)V",
        activity.object());
#else
    if (downloadUrl_.isValid()) {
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

void AutoUpdater::finishCheck(bool manual, const UpdateCandidate& candidate, const QString& error) {
    latestVersion_ = candidate.version;
    updateIdentifier_ = latestVersion_;
    downloadUrl_ = candidate.downloadUrl;
    errorString_ = error;
    checking_ = false;
    emit updateStateChanged();
    emit updateCheckCompleted(manual);

    const QString ignoredVersion = QSettings().value(QString::fromLatin1(ignoredVersionKey)).toString();
    if (shouldOfferUpdate(updateAvailable(), updateIdentifier_, ignoredVersion, manual)) {
        emit updateReady(manual);
    }
}

#ifdef Q_OS_ANDROID
void AutoUpdater::handleAndroidCheckResult(bool available, int versionCode, const QString& error) {
    androidUpdateAvailable_ = available;
    latestVersion_ = versionCode > 0 ? QString::number(versionCode) : QString();
    updateIdentifier_ = versionCode > 0 ? android_update_identifier(versionCode) : QString();
    downloadUrl_.clear();
    errorString_ = error;
    checking_ = false;
    emit updateStateChanged();
    emit updateCheckCompleted(manualCheck_);

    const QString ignoredVersion = QSettings().value(QString::fromLatin1(ignoredVersionKey)).toString();
    if (shouldOfferUpdate(updateAvailable(), updateIdentifier_, ignoredVersion, manualCheck_)) {
        emit updateReady(manualCheck_);
    }
}

void AutoUpdater::handleAndroidFlowError(const QString& error) {
    errorString_ = error;
    emit updateStateChanged();
    emit updateCheckCompleted(true);
}
#endif

} // namespace zinc::ui

#ifdef Q_OS_ANDROID
extern "C" JNIEXPORT void JNICALL
Java_com_zincnotes_zinc_InAppUpdateBridge_nativeOnUpdateCheckResult(
    JNIEnv*, jclass, jboolean available, jint versionCode, jstring error) {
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
        Q_ARG(QString, errorString));
}

extern "C" JNIEXPORT void JNICALL
Java_com_zincnotes_zinc_InAppUpdateBridge_nativeOnUpdateFlowError(
    JNIEnv*, jclass, jstring error) {
    const QString errorString = error ? QJniObject(error).toString() : QString();
    zinc::ui::invoke_android_callback("handleAndroidFlowError", errorString);
}
#endif
