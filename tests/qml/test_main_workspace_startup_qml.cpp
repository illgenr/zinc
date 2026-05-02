#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QString tryStartSyncBlock(const QString& mainQml) {
    const auto marker = QStringLiteral("function tryStartSync()");
    const auto pos = mainQml.indexOf(marker);
    if (pos < 0) return {};
    return mainQml.mid(pos, 1800);
}

} // namespace

TEST_CASE("QML: startup sync recovery only infers a workspace when paired devices agree", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto block = tryStartSyncBlock(main);
    REQUIRE(!block.isEmpty());

    REQUIRE(block.contains(QStringLiteral("if (root.pairingFlowActive)")));
    REQUIRE(block.contains(QStringLiteral("tryStartSync suppressed pairingFlowActive=true")));
    REQUIRE(block.contains(QStringLiteral("uniqueWorkspaceNames")));
    REQUIRE(block.contains(QStringLiteral("uniqueWorkspaceNames.length === 1")));
    REQUIRE_FALSE(block.contains(QStringLiteral("var wsId = devices[0].workspaceId")));
}

TEST_CASE("QML: Main promotes the first live peer after successful pairing", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var pendingPostPairPromotion: null")));
    REQUIRE(main.contains(QStringLiteral("onPairingSucceededApplied: function(workspaceName, peerHost, peerPort, peerDeviceName)")));
    REQUIRE(main.contains(QStringLiteral("SYNCUI: pendingPostPairPromotion")));
    REQUIRE(main.contains(QStringLiteral("SYNCUI: promoted post-pair live peer")));
}

TEST_CASE("QML: Main resets sync coordinator state when the database is recreated", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function resetSyncSessionState()")));
    REQUIRE(main.contains(QStringLiteral("appSyncController.resetSyncSessionState()")));
    REQUIRE(main.contains(QStringLiteral("function onDatabasePathChanged()")));
    REQUIRE(main.contains(QStringLiteral("function onSchemaVersionChanged()")));
    REQUIRE(main.contains(QStringLiteral("root.resetSyncSessionState()")));
}

TEST_CASE("QML: Main defines view history navigation helpers", "[qml][history]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var viewBackHistory: []")));
    REQUIRE(main.contains(QStringLiteral("property var viewForwardHistory: []")));
    REQUIRE(main.contains(QStringLiteral("function navigateToPage(pageId, options)")));
    REQUIRE(main.contains(QStringLiteral("function navigateBackInHistory()")));
    REQUIRE(main.contains(QStringLiteral("function navigateForwardInHistory()")));
    REQUIRE(main.contains(QStringLiteral("function resolveHistoryReplacementAfterRemoval(removedPageId)")));
    REQUIRE(main.contains(QStringLiteral("const historyCandidate = root.resolveHistoryReplacementAfterRemoval(removedPageId)")));
    REQUIRE(main.contains(QStringLiteral("root.navigateToPage(replacementId, {")));
    REQUIRE(main.contains(QStringLiteral("recordHistory: false")));
}

TEST_CASE("QML: Main exposes back/forward buttons beside editor mode toggle", "[qml][history]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("id: viewHistoryBackButton")));
    REQUIRE(main.contains(QStringLiteral("id: viewHistoryForwardButton")));
    REQUIRE(main.contains(QStringLiteral("id: editorModeToggleButton")));
    REQUIRE(main.contains(QStringLiteral("onClicked: root.navigateBackInHistory()")));
    REQUIRE(main.contains(QStringLiteral("onClicked: root.navigateForwardInHistory()")));
}

TEST_CASE("QML: Main exposes configurable history navigation shortcuts", "[qml][history][shortcuts]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("sequence: ShortcutPreferences.navigateBackShortcut")));
    REQUIRE(main.contains(QStringLiteral("sequence: ShortcutPreferences.navigateForwardShortcut")));
    REQUIRE(main.contains(QStringLiteral("enabled: !isMobile && root.canNavigateBackInHistory()")));
    REQUIRE(main.contains(QStringLiteral("enabled: !isMobile && root.canNavigateForwardInHistory()")));
    REQUIRE(main.contains(QStringLiteral("onActivated: root.navigateBackInHistory()")));
    REQUIRE(main.contains(QStringLiteral("onActivated: root.navigateForwardInHistory()")));
}
