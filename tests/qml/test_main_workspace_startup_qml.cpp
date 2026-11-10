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

TEST_CASE("QML: startup sync always configures through tryAutoStart", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto block = tryStartSyncBlock(main);
    REQUIRE(!block.isEmpty());

    REQUIRE(block.contains(QStringLiteral("if (root.pairingFlowActive)")));
    REQUIRE(block.contains(QStringLiteral("tryStartSync suppressed pairingFlowActive=true")));
    REQUIRE(block.contains(QStringLiteral("appSyncController.tryAutoStart(\"Zinc Device\")")));
    // SyncController migrates the legacy name itself; no QML fallback and no unconfigured listener.
    REQUIRE_FALSE(main.contains(QStringLiteral("uniqueWorkspaceNames")));
    REQUIRE_FALSE(main.contains(QStringLiteral("startPairingListener")));
}

TEST_CASE("QML: the reconnect timer dials every paired device", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto start = main.indexOf(QStringLiteral("id: syncReconnectTimer"));
    REQUIRE(start >= 0);
    const auto timer = main.mid(start, 1600);
    REQUIRE(timer.contains(QStringLiteral("appSyncController.connectToPeer(d.deviceId, d.host, d.port)")));
    REQUIRE_FALSE(timer.contains(QStringLiteral("workspaceName")));
}

TEST_CASE("QML: Main opens discovery-based device pairing", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("id: pairingDialog")));
    REQUIRE(main.contains(QStringLiteral("onPairDeviceRequested:")));
    REQUIRE(main.contains(QStringLiteral("pairingDialog.open()")));
    REQUIRE_FALSE(main.contains(QStringLiteral("pendingPostPairPromotion")));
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

    REQUIRE(main.contains(QStringLiteral("property var editorTabHistoryById: ({})")));
    REQUIRE(main.contains(QStringLiteral("function activeEditorTabHistory()")));
    REQUIRE(main.contains(QStringLiteral("function updateActiveEditorTabHistory(back, forward)")));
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
