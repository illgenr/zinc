#include "ui/AutoUpdater.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QUrl>
#include <QQmlComponent>
#include <QQmlEngine>
#include <memory>
#include "ui/qml_types.hpp"

using zinc::ui::compareVersions;
using zinc::ui::shouldOfferUpdate;
using zinc::ui::selectDesktopUpdateCandidate;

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
    REQUIRE(mainContents.contains(QStringLiteral("Qt.platform.os === \"android\"")));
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
