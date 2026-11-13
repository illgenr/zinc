#include "ui/AutoUpdater.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QString>
#include <QTest>
#include <QUrl>
#include <QQmlComponent>
#include <QQmlEngine>
#include <memory>
#include "ui/qml_types.hpp"

using zinc::ui::compareVersions;
using zinc::ui::shouldOfferUpdate;
using zinc::ui::selectDesktopUpdateCandidate;
using zinc::ui::androidUpdateErrorMessage;

namespace {

QString desktop_download_html() {
    return QStringLiteral(R"(
        <a href="/release/v1.2.0/Zinc-1.2.0-x86_64.AppImage">Linux</a>
        <a href="/release/v1.2.0/Zinc-1.2.0-mac.zip">Mac</a>
        <a href="/release/v1.2.0/Zinc-1.2.0-win.7z">Windows archive</a>
        <a href="/release/v1.2.0/Zinc-1.2.0.exe">Windows installer</a>
        <a href="/release/v1.10.0/Zinc-1.10.0-x86_64.AppImage">Linux new</a>
    )");
}

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("AutoUpdater compares dotted versions numerically", "[updates]") {
    REQUIRE(compareVersions(QStringLiteral("1.2.0"), QStringLiteral("1.10.0")) < 0);
    REQUIRE(compareVersions(QStringLiteral("v1.10.0"), QStringLiteral("1.2.0")) > 0);
    REQUIRE(compareVersions(QStringLiteral("1.2"), QStringLiteral("1.2.0")) == 0);
}

TEST_CASE("AutoUpdater selects latest Linux desktop asset from download page HTML", "[updates]") {
    const auto candidate = selectDesktopUpdateCandidate(
        desktop_download_html(),
        QUrl(QStringLiteral("https://zincnotes.com/download/desktop/")),
        QStringLiteral("linux"));

    REQUIRE(candidate.version == QStringLiteral("1.10.0"));
    REQUIRE(candidate.downloadUrl == QUrl(QStringLiteral("https://zincnotes.com/release/v1.10.0/Zinc-1.10.0-x86_64.AppImage")));
}

TEST_CASE("AutoUpdater selects Windows installer over archive", "[updates]") {
    const auto candidate = selectDesktopUpdateCandidate(
        desktop_download_html(),
        QUrl(QStringLiteral("https://zincnotes.com/download/desktop/")),
        QStringLiteral("windows"));

    REQUIRE(candidate.version == QStringLiteral("1.2.0"));
    REQUIRE(candidate.downloadUrl == QUrl(QStringLiteral("https://zincnotes.com/release/v1.2.0/Zinc-1.2.0.exe")));
}

TEST_CASE("AutoUpdater selects the macOS DMG named by the release script", "[updates]") {
    const auto candidate = selectDesktopUpdateCandidate(
        QStringLiteral(R"(<a href="/release/v2.2.0/Zinc-2.2.0.dmg">Mac</a>
                          <a href="/release/v2.2.0/Zinc-2.2.0-x86_64.AppImage">Linux</a>)"),
        QUrl(QStringLiteral("https://zincnotes.com/download/desktop/")),
        QStringLiteral("macos"));

    REQUIRE(candidate.version == QStringLiteral("2.2.0"));
    REQUIRE(candidate.downloadUrl == QUrl(QStringLiteral("https://zincnotes.com/release/v2.2.0/Zinc-2.2.0.dmg")));
}

TEST_CASE("AutoUpdater suppresses only the ignored automatic update", "[updates]") {
    REQUIRE(shouldOfferUpdate(true, QStringLiteral("android:10202"), QString(), false));
    REQUIRE_FALSE(shouldOfferUpdate(true,
                                    QStringLiteral("android:10202"),
                                    QStringLiteral("android:10202"),
                                    false));
    REQUIRE(shouldOfferUpdate(true,
                              QStringLiteral("android:10203"),
                              QStringLiteral("android:10202"),
                              false));
    REQUIRE(shouldOfferUpdate(true,
                              QStringLiteral("android:10202"),
                              QStringLiteral("android:10202"),
                              true));
    REQUIRE_FALSE(shouldOfferUpdate(false, QString(), QString(), true));
}

TEST_CASE("AutoUpdater explains Play errors for builds not installed from Play", "[updates][android]") {
    // InstallErrorCode.ERROR_APP_NOT_OWNED: sideloaded debug or release APK.
    const QString notOwned = androidUpdateErrorMessage(-10, QStringLiteral("-10: Install Error(-10)"));
    REQUIRE(notOwned.contains(QStringLiteral("Google Play")));
    REQUIRE(notOwned.contains(QStringLiteral("debug")));
    REQUIRE_FALSE(notOwned.contains(QStringLiteral("-10")));

    // InstallErrorCode.ERROR_PLAY_STORE_NOT_FOUND
    REQUIRE(androidUpdateErrorMessage(-9, QStringLiteral("raw")).contains(QStringLiteral("Google Play")));

    // Other codes keep Play's own message, or a generic one when it is empty.
    REQUIRE(androidUpdateErrorMessage(-2, QStringLiteral("raw")) == QStringLiteral("raw"));
    REQUIRE(androidUpdateErrorMessage(0, QStringLiteral("raw")) == QStringLiteral("raw"));
    REQUIRE_FALSE(androidUpdateErrorMessage(-2, QString()).isEmpty());
    REQUIRE(androidUpdateErrorMessage(0, QString()).isEmpty());
}

TEST_CASE("QML: About settings exposes update check", "[qml][settings][updates]") {
    const auto aboutContents =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/AboutSettingsPage.qml"));
    REQUIRE(!aboutContents.isEmpty());
    REQUIRE(aboutContents.contains(QStringLiteral("AutoUpdater.checkForUpdates(true)")));
    REQUIRE(aboutContents.contains(QStringLiteral("text: AutoUpdater.checking ? qsTr(\"Checking...\") : qsTr(\"Check for updates\")")));

    const auto mainContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainContents.isEmpty());
    REQUIRE(mainContents.contains(QStringLiteral("id: updateAvailableDialog")));
    REQUIRE(mainContents.contains(QStringLiteral("AutoUpdater.downloadAndInstall()")));
    REQUIRE(mainContents.contains(QStringLiteral("AutoUpdater.ignoreLatestVersion()")));
    REQUIRE(mainContents.contains(QStringLiteral("AutoUpdater.checkForUpdates(false)")));
    REQUIRE(mainContents.contains(QStringLiteral("text: qsTr(\"Not now\")")));
    REQUIRE(mainContents.contains(QStringLiteral("text: qsTr(\"Don't remind me\")")));
    REQUIRE(mainContents.contains(QStringLiteral("text: qsTr(\"Update\")")));
    REQUIRE(mainContents.contains(QStringLiteral("SettingsPages.SettingsButton")));
    REQUIRE(mainContents.contains(QStringLiteral("PlatformInfo.os === \"android\"")));
}


TEST_CASE("Android updater package uses the current Play in-app update API", "[updates][android]") {
    const auto gradle = readAllText(QStringLiteral(QT_TESTCASE_SOURCEDIR "/android/build.gradle"));
    const auto bridge = readAllText(QStringLiteral(
        QT_TESTCASE_SOURCEDIR "/android/src/com/zincnotes/zinc/InAppUpdateBridge.java"));

    REQUIRE(gradle.contains(QStringLiteral("com.google.android.play:app-update:2.1.0")));
    REQUIRE(bridge.contains(QStringLiteral("AppUpdateManagerFactory.create")));
    REQUIRE(bridge.contains(QStringLiteral("UpdateAvailability.UPDATE_AVAILABLE")));
    REQUIRE(bridge.contains(QStringLiteral("AppUpdateType.IMMEDIATE")));
    REQUIRE(bridge.contains(QStringLiteral("startUpdateFlowForResult")));
    REQUIRE(bridge.contains(QStringLiteral("InstallException")));
    REQUIRE(bridge.contains(QStringLiteral("getErrorCode()")));
}

TEST_CASE("QML: About Zinc displays bundled selectable licenses", "[qml][about]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/zinc/qml/dialogs/AboutDialog.qml")));
    std::unique_ptr<QObject> dialog(component.create());
    INFO(component.errorString().toStdString());
    REQUIRE(dialog);
    auto* selector = dialog->findChild<QObject*>(QStringLiteral("aboutLicenseSelector"));
    auto* text = dialog->findChild<QObject*>(QStringLiteral("aboutLicenseText"));
    REQUIRE(selector);
    REQUIRE(text);
    REQUIRE(selector->property("count").toInt() == 2);
    REQUIRE(text->property("text").toString().contains(QStringLiteral("Raleigh Illgen")));
    REQUIRE(text->property("readOnly").toBool());
    REQUIRE(text->property("selectByMouse").toBool());
    selector->setProperty("currentIndex", 1);
    REQUIRE(text->property("text").toString().contains(QStringLiteral("GNU GENERAL PUBLIC LICENSE")));
    REQUIRE(text->property("text").toString().contains(QStringLiteral("END OF TERMS AND CONDITIONS")));
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(main.contains(QStringLiteral("onTriggered: aboutDialog.open()")));
}

namespace {

std::unique_ptr<QObject> createUpdateDialogHost(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480; height: 600; visible: true\n"
        "    property alias prompt: promptDialog\n"
        "    property alias restart: restartDialog\n"
        "    AutoUpdatePromptDialog { id: promptDialog; currentVersion: \"2.1.0\"; latestVersion: \"2.2.0\" }\n"
        "    UpdateRestartDialog { id: restartDialog; latestVersion: \"2.2.0\" }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/UpdateDialogHost.qml")));
    INFO(component.errorString().toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

} // namespace

TEST_CASE("QML: Auto-update prompt reports Yes/No and don't ask again", "[qml][updates]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    auto host = createUpdateDialogHost(engine);
    REQUIRE(host);
    auto* dialog = qvariant_cast<QObject*>(host->property("prompt"));
    REQUIRE(dialog);
    QSignalSpy answered(dialog, SIGNAL(answered(bool,bool)));

    const auto openDialog = [dialog]() {
        QMetaObject::invokeMethod(dialog, "open");
        QTRY_VERIFY(dialog->property("opened").toBool());
    };

    SECTION("Yes with don't ask again") {
        openDialog();
        auto* checkBox = dialog->findChild<QObject*>(QStringLiteral("autoUpdateDontAskAgain"));
        REQUIRE(checkBox);
        CHECK_FALSE(checkBox->property("checked").toBool());
        checkBox->setProperty("checked", true);
        auto* yes = dialog->findChild<QObject*>(QStringLiteral("autoUpdateYesButton"));
        REQUIRE(yes);
        QMetaObject::invokeMethod(yes, "clicked");
        REQUIRE(answered.count() == 1);
        CHECK(answered.first().at(0).toBool());
        CHECK(answered.first().at(1).toBool());
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }

    SECTION("No without don't ask again") {
        openDialog();
        auto* no = dialog->findChild<QObject*>(QStringLiteral("autoUpdateNoButton"));
        REQUIRE(no);
        QMetaObject::invokeMethod(no, "clicked");
        REQUIRE(answered.count() == 1);
        CHECK_FALSE(answered.first().at(0).toBool());
        CHECK_FALSE(answered.first().at(1).toBool());
    }

    SECTION("Dismissing counts as No for this version") {
        openDialog();
        QMetaObject::invokeMethod(dialog, "reject");
        REQUIRE(answered.count() == 1);
        CHECK_FALSE(answered.first().at(0).toBool());
        CHECK_FALSE(answered.first().at(1).toBool());
    }
}

TEST_CASE("QML: Update restart notice restarts only on Restart now", "[qml][updates]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    auto host = createUpdateDialogHost(engine);
    REQUIRE(host);
    auto* dialog = qvariant_cast<QObject*>(host->property("restart"));
    REQUIRE(dialog);
    QSignalSpy restart(dialog, SIGNAL(restartChosen()));

    QMetaObject::invokeMethod(dialog, "open");
    QTRY_VERIFY(dialog->property("opened").toBool());
    QMetaObject::invokeMethod(dialog->findChild<QObject*>(QStringLiteral("updateRestartLaterButton")), "clicked");
    CHECK(restart.isEmpty());
    QTRY_VERIFY(!dialog->property("visible").toBool());

    QMetaObject::invokeMethod(dialog, "open");
    QTRY_VERIFY(dialog->property("opened").toBool());
    QMetaObject::invokeMethod(dialog->findChild<QObject*>(QStringLiteral("updateRestartNowButton")), "clicked");
    CHECK(restart.count() == 1);
}

TEST_CASE("QML: About settings edits the update install mode", "[qml][settings][updates]") {
    zinc::ui::registerQmlTypes();
    QSettings().remove(QStringLiteral("updates/install_mode"));
    const auto cleanup = qScopeGuard([]() { QSettings().remove(QStringLiteral("updates/install_mode")); });
    auto* updater = zinc::ui::AutoUpdater::create(nullptr, nullptr);

    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/zinc/qml/dialogs/settings/AboutSettingsPage.qml")));
    std::unique_ptr<QObject> page(component.create());
    INFO(component.errorString().toStdString());
    REQUIRE(page);
    auto* combo = page->findChild<QObject*>(QStringLiteral("updateInstallModeCombo"));
    REQUIRE(combo);
    CHECK(combo->property("currentValue").toString() == QStringLiteral("ask"));

    combo->setProperty("currentIndex", 1);
    QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 1));
    CHECK(updater->installMode() == QStringLiteral("automatic"));

    updater->setInstallMode(QStringLiteral("manual"));
    CHECK(combo->property("currentValue").toString() == QStringLiteral("manual"));

    auto* restartButton = page->findChild<QObject*>(QStringLiteral("updateRestartButton"));
    REQUIRE(restartButton);
    CHECK_FALSE(restartButton->property("visible").toBool());
}
