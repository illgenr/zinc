#include "ui/AutoUpdater.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QUrl>

using zinc::ui::compareVersions;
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

TEST_CASE("QML: About settings exposes update check", "[qml][settings][updates]") {
    const auto aboutContents =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/AboutSettingsPage.qml"));
    REQUIRE(!aboutContents.isEmpty());
    REQUIRE(aboutContents.contains(QStringLiteral("AutoUpdater.checkForUpdates(true)")));
    REQUIRE(aboutContents.contains(QStringLiteral("text: AutoUpdater.checking ? \"Checking...\" : \"Check for updates\"")));

    const auto mainContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainContents.isEmpty());
    REQUIRE(mainContents.contains(QStringLiteral("id: updateAvailableDialog")));
    REQUIRE(mainContents.contains(QStringLiteral("AutoUpdater.downloadAndInstall()")));
    REQUIRE(mainContents.contains(QStringLiteral("AutoUpdater.ignoreLatestVersion()")));
    REQUIRE(mainContents.contains(QStringLiteral("AutoUpdater.checkForUpdates(false)")));
}
