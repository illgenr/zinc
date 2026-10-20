#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QString>
#include <QStringList>

namespace {

QString readAllText(const QStringList& candidatePaths) {
    for (const auto& path : candidatePaths) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        const auto text = QString::fromUtf8(file.readAll());
        if (!text.isEmpty()) {
            return text;
        }
    }
    return {};
}

} // namespace

TEST_CASE("QML: General settings exposes remember-window-position toggle", "[qml][settings][window]") {
    const auto pageContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/dialogs/settings/GeneralSettingsPage.qml"))
    });
    REQUIRE(!pageContents.isEmpty());

    REQUIRE(pageContents.contains(QStringLiteral("Remember window position")));
    REQUIRE(pageContents.contains(QStringLiteral("rememberWindowPositionOnStartup")));
    REQUIRE(pageContents.contains(QStringLiteral("View history depth")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.viewHistoryDepth")));
    REQUIRE(pageContents.contains(QStringLiteral("Enable logging")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.loggingEnabled")));
    REQUIRE(pageContents.contains(QStringLiteral("Log size")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.logSizeMb")));
    REQUIRE(pageContents.contains(QStringLiteral("Log location")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.logLocation")));
}

TEST_CASE("QML: Page Tree settings owns page tree preferences", "[qml][settings][pagetree]") {
    const auto generalContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/dialogs/settings/GeneralSettingsPage.qml"))
    });
    const auto pageContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/PageTreeSettingsPage.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/dialogs/settings/PageTreeSettingsPage.qml"))
    });
    const auto dialogContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/dialogs/SettingsDialog.qml"))
    });
    REQUIRE(!pageContents.isEmpty());
    REQUIRE(dialogContents.contains(QStringLiteral("label: qsTr(\"Page Tree\")")));
    REQUIRE(dialogContents.count(QStringLiteral("SettingsPages.PageTreeSettingsPage {}")) == 2);

    for (const auto* moved : {"Autohide page tree when unfocused", "Jump to new page on creation",
                              "Page tree title display", "Page tree left click",
                              "Search collapsed pages", "Page search timeout"}) {
        INFO(moved);
        REQUIRE(pageContents.contains(QString::fromUtf8(moved)));
        REQUIRE_FALSE(generalContents.contains(QString::fromUtf8(moved)));
    }
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.pageTreeTitleDisplayMode")));
    REQUIRE(pageContents.contains(QStringLiteral("\"Wrap\"")));
    REQUIRE(pageContents.contains(QStringLiteral("\"Truncate with ellipses\"")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.pageTreeTypeaheadTimeoutMs")));
    REQUIRE(pageContents.contains(QStringLiteral("qsTr(\"%1 ms\").arg(value)")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.pageTreeNumericTitleSort = currentIndex === 1")));
    REQUIRE(pageContents.contains(QStringLiteral("Show shared pages at top")));
    REQUIRE(pageContents.contains(QStringLiteral("GeneralPreferences.pageTreeSharedPagesFirst = checked")));
}

TEST_CASE("QML: General preferences stores remember-window-position setting", "[qml][settings][window]") {
    const auto prefsContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/preferences/GeneralPreferences.qml"))
    });
    REQUIRE(!prefsContents.isEmpty());

    REQUIRE(prefsContents.contains(QStringLiteral("property bool rememberWindowPositionOnStartup")));
    REQUIRE(prefsContents.contains(QStringLiteral("onRememberWindowPositionOnStartupChanged")));
    REQUIRE(prefsContents.contains(QStringLiteral("property bool loggingEnabled")));
    REQUIRE(prefsContents.contains(QStringLiteral("property int logSizeMb")));
    REQUIRE(prefsContents.contains(QStringLiteral("property int viewHistoryDepth")));
    REQUIRE(prefsContents.contains(QStringLiteral("property string logLocation")));
    REQUIRE(prefsContents.contains(QStringLiteral("property string pageTreeTitleDisplayMode: \"wrap\"")));
    REQUIRE(prefsContents.contains(QStringLiteral("property int pageTreeTypeaheadTimeoutMs: 700")));
    REQUIRE(prefsContents.contains(QStringLiteral("onPageTreeTitleDisplayModeChanged")));
    REQUIRE(prefsContents.contains(QStringLiteral("onPageTreeTypeaheadTimeoutMsChanged")));
    REQUIRE(prefsContents.contains(QStringLiteral("onLoggingEnabledChanged")));
    REQUIRE(prefsContents.contains(QStringLiteral("onLogSizeMbChanged")));
    REQUIRE(prefsContents.contains(QStringLiteral("onViewHistoryDepthChanged")));
}

TEST_CASE("QML: Main window persistence is gated by general remember-window-position setting", "[qml][settings][window]") {
    const auto mainContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/Main.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/Main.qml"))
    });
    REQUIRE(!mainContents.isEmpty());

    REQUIRE(mainContents.contains(QStringLiteral("DataStore.windowGeometry()")));
    REQUIRE(mainContents.contains(QStringLiteral("GeneralPreferences.rememberWindowPositionOnStartup")));
    REQUIRE(mainContents.contains(QStringLiteral("DataStore.setWindowGeometry(geometry)")));
    REQUIRE(mainContents.contains(QStringLiteral("width: root.width")));
    REQUIRE(mainContents.contains(QStringLiteral("height: root.height")));
}

TEST_CASE("QML: Main persists page tree width only when closing", "[qml][settings][pagetree]") {
    const auto mainContents = readAllText({
        QStringLiteral(":/qt/qml/zinc/qml/Main.qml"),
        QDir::cleanPath(QDir::currentPath() + QStringLiteral("/../qml/Main.qml"))
    });
    REQUIRE(!mainContents.isEmpty());

    REQUIRE(mainContents.contains(QStringLiteral("property bool uiLayoutPersistenceEnabled")));
    REQUIRE(mainContents.contains(QStringLiteral("if (!root.uiLayoutPersistenceEnabled) return")));
    REQUIRE(mainContents.contains(QStringLiteral("DataStore.pageTreeSidebarWidth(")));
    REQUIRE(mainContents.contains(QStringLiteral("SplitView.preferredWidth: root.pageTreeSidebarWidth")));
    REQUIRE(mainContents.contains(QStringLiteral("onWidthChanged: root.capturePageTreeSidebarWidth()")));
    REQUIRE(mainContents.contains(QStringLiteral("DataStore.setPageTreeSidebarWidth(")));
    REQUIRE(mainContents.contains(QStringLiteral("root.persistPageTreeSidebarWidth()")));

    const qsizetype captureIndex = mainContents.indexOf(QStringLiteral("function capturePageTreeSidebarWidth()"));
    const qsizetype persistIndex = mainContents.indexOf(QStringLiteral("function persistPageTreeSidebarWidth()"));
    REQUIRE(captureIndex >= 0);
    REQUIRE(persistIndex > captureIndex);
    REQUIRE(!mainContents.mid(captureIndex, persistIndex - captureIndex)
                 .contains(QStringLiteral("DataStore.setPageTreeSidebarWidth(")));
}
