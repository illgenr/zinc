#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: Main relays incoming snapshots after applying updates", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("dataStore: DataStore")));
    REQUIRE(main.contains(QStringLiteral("applyIncomingEnabled: !(pairingDialog && pairingDialog.visible)")));
    REQUIRE(main.contains(QStringLiteral("localAutoSyncEnabled: SyncPreferences.autoSyncEnabled")));
    REQUIRE(main.contains(QStringLiteral("pairingFlowActive: root.pairingFlowActive")));
    REQUIRE(main.contains(QStringLiteral("developerConsoleController.debugSyncUi")));
    REQUIRE(!main.contains(QStringLiteral("onIncomingSnapshotsApplied: function() {")));
}

TEST_CASE("QML: Main title preview helper guards mobile tree on desktop", "[qml][sync][title]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto fnPos = main.indexOf(QStringLiteral("function previewPageTitleInTrees("));
    REQUIRE(fnPos >= 0);
    const auto fnBlock = main.mid(fnPos, 600);
    REQUIRE(fnBlock.contains(QStringLiteral("typeof mobilePageTree !== \"undefined\"")));
}

TEST_CASE("QML: Main keeps title edits as preview until commit", "[qml][sync][title]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("root.previewPageTitleInTrees(")));
    REQUIRE(main.contains(QStringLiteral("root.commitPageTitleInTrees(pageId, newTitle)")));
    REQUIRE(!main.contains(QStringLiteral("function schedulePageTitleSync(pageId, newTitle)")));
    REQUIRE(!main.contains(QStringLiteral("id: pageTitleSyncTimer")));
}

TEST_CASE("QML: Main presence includes title fallback from current page", "[qml][sync][title]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function presenceTitlePreviewForPage(pageId)")));
    REQUIRE(main.contains(QStringLiteral("if (currentPage && currentPage.id === pageId)")));
    REQUIRE(main.contains(QStringLiteral("return currentPage.title || \"\"")));
    REQUIRE(main.contains(QStringLiteral("const titlePreview = root.presenceTitlePreviewForPage(presencePageId)")));
}

TEST_CASE("QML: Main displays remote title preview in active page title", "[qml][sync][title]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function remoteTitlePreviewForPage(pageId)")));
    REQUIRE(main.contains(QStringLiteral("function displayPageTitle(pageId, fallbackTitle)")));
    REQUIRE(main.contains(QStringLiteral("pageTitle: tabPage ? root.displayPageTitle(tabPage.id, tabPage.title) : \"\"")));
}

TEST_CASE("QML: Main does not persist title cursor as block cursor", "[qml][sync][title]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(main.contains(QStringLiteral("if (blockIndex >= 0) {")));
    REQUIRE(main.contains(QStringLiteral("root.scheduleCursorPersist(pageId, blockIndex, cursorPos)")));
}

TEST_CASE("QML: Main refreshes paired device metadata from live peer announcements", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function onPeerDiscovered(deviceId, deviceName, host, port)")));
    REQUIRE(main.contains(QStringLiteral("function onPeerHelloReceived(deviceId, deviceName, host, port)")));
    REQUIRE(main.contains(QStringLiteral("DataStore.setPairedDeviceName(deviceId, deviceName)")));
}

TEST_CASE("QML: accepting a device pairing request only saves the pairing", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto start = main.indexOf(QStringLiteral("id: incomingHostnamePairDialog"));
    const auto end = main.indexOf(QStringLiteral("text: qsTr(\"Don't Accept\")"), start);
    REQUIRE(start >= 0);
    REQUIRE(end > start);
    const auto dialog = main.mid(start, end - start);
    REQUIRE(dialog.contains(QStringLiteral("appSyncController.sendPairingResponse(id, true, \"\")")));
    REQUIRE(dialog.contains(QStringLiteral("DataStore.savePairedDevice(id, name)")));
    REQUIRE(dialog.contains(QStringLiteral("appSyncController.approvePeer(id, true)")));
    // No workspace detail, and no reconfigure or restart after pairing.
    REQUIRE_FALSE(dialog.contains(QStringLiteral("detailLabel")));
    REQUIRE_FALSE(dialog.contains(QStringLiteral("configure(")));
    REQUIRE_FALSE(dialog.contains(QStringLiteral("stopSync")));
    REQUIRE_FALSE(main.contains(QStringLiteral(".configure(")));
}

TEST_CASE("QML: Main has no workspace mismatch flow", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE_FALSE(main.contains(QStringLiteral("peerWorkspaceMismatch")));
    REQUIRE_FALSE(main.contains(QStringLiteral("PeerWorkspaceMismatch")));
    REQUIRE_FALSE(main.contains(QStringLiteral("adoptPeerWorkspaceAndRepair")));
    REQUIRE_FALSE(main.contains(QStringLiteral("Use Peer Workspace")));
    REQUIRE_FALSE(main.contains(QStringLiteral("suggestedWorkspaceName")));
    REQUIRE_FALSE(main.contains(QStringLiteral("workspaceId")));
}

TEST_CASE("QML: Main can suppress repair prompts until manual retry", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var repairRejectedByDeviceId: ({})")));
    REQUIRE(main.contains(QStringLiteral("function rejectRepairUntilManual(deviceId)")));
    REQUIRE(main.contains(QStringLiteral("function clearRepairRejection(deviceId)")));
    REQUIRE(main.contains(QStringLiteral("if (isRepairRejected(deviceId))")));
    REQUIRE(main.contains(QStringLiteral("if (isRepairRejected(id)) {")));
    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"Close\")")));
    REQUIRE(main.contains(QStringLiteral("id: repairDetailsScroll")));
    REQUIRE(main.contains(QStringLiteral("rejectRepairUntilManual(repairRequiredDialog.pairedDeviceId)")));
}

TEST_CASE("QML: Main warns on sync compatibility mismatches", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function onPeerSchemaMismatch(deviceId, remoteDbSchemaVersion, localDbSchemaVersion, deviceName, host, port)")));
    REQUIRE(main.contains(QStringLiteral("repairRequiredDialog.titleText = qsTr(\"Sync Blocked\")")));
    REQUIRE(main.contains(QStringLiteral("Update both devices to compatible Zinc versions before syncing.")));
    REQUIRE(main.contains(QStringLiteral("function onPeerClientVersionMismatch(deviceId, remoteClientVersion, localClientVersion, deviceName, host, port)")));
    REQUIRE(main.contains(QStringLiteral("repairRequiredDialog.titleText = qsTr(\"Sync Warning\")")));
    REQUIRE(main.contains(QStringLiteral("Sync will continue, but behavior may differ.")));
    REQUIRE(main.contains(QStringLiteral("function onPeerClientVersionIncompatible(deviceId, remoteClientVersion, localClientVersion, deviceName, host, port)")));
    REQUIRE(main.contains(QStringLiteral("Update both devices to the same major version of Zinc before syncing.")));
}

TEST_CASE("QML: Main lets users dismiss client version mismatch reminders for this version", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"Close and don't remind me for this version\")")));
    REQUIRE(main.contains(QStringLiteral("SyncPreferences.dismissClientVersionMismatch(")));
    REQUIRE(main.contains(QStringLiteral("repairRequiredDialog.clearVersionMismatchContext()")));

    const auto incompatiblePos = main.indexOf(QStringLiteral("function onPeerClientVersionIncompatible("));
    REQUIRE(incompatiblePos >= 0);
    const auto incompatibleBlock = main.mid(incompatiblePos, 1500);
    REQUIRE(incompatibleBlock.contains(QStringLiteral("blockedReconnectUntilByDeviceId[deviceId] = Date.now() + 60000")));
    REQUIRE(incompatibleBlock.contains(QStringLiteral("SyncPreferences.isClientVersionMismatchDismissed(deviceId, localClientVersion, remoteClientVersion)")));
    REQUIRE(incompatibleBlock.contains(QStringLiteral("repairRequiredDialog.canDismissForVersion = true")));

    const auto mismatchPos = main.indexOf(QStringLiteral("function onPeerClientVersionMismatch("));
    REQUIRE(mismatchPos >= 0);
    const auto mismatchBlock = main.mid(mismatchPos, 1500);
    REQUIRE(mismatchBlock.contains(QStringLiteral("SyncPreferences.isClientVersionMismatchDismissed(deviceId, localClientVersion, remoteClientVersion)")));
    REQUIRE(mismatchBlock.contains(QStringLiteral("repairRequiredDialog.canDismissForVersion = true")));
}

TEST_CASE("QML: Main coalesces incoming snapshots before applying", "[qml][sync][performance]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(!main.contains(QStringLiteral("property var _pendingIncomingPages: []")));
    REQUIRE(!main.contains(QStringLiteral("property var _pendingIncomingDeletedPages: []")));
    REQUIRE(!main.contains(QStringLiteral("property var _pendingIncomingNotebooks: []")));
    REQUIRE(!main.contains(QStringLiteral("property var _pendingIncomingDeletedNotebooks: []")));
    REQUIRE(!main.contains(QStringLiteral("property var _pendingIncomingAttachments: []")));
    REQUIRE(!main.contains(QStringLiteral("property var _pendingIncomingBlocks: []")));
    REQUIRE(!main.contains(QStringLiteral("id: incomingSnapshotCoalesceTimer")));
    REQUIRE(!main.contains(QStringLiteral("function flushPendingIncomingSnapshots()")));
    REQUIRE(main.contains(QStringLiteral("applyIncomingEnabled: !(pairingDialog && pairingDialog.visible)")));
}

TEST_CASE("QML: Main debounces realtime outgoing snapshots", "[qml][sync][performance]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(!main.contains(QStringLiteral("property int realtimeSnapshotDebounceMs: 75")));
    REQUIRE(!main.contains(QStringLiteral("property int fallbackSnapshotDebounceMs: 200")));
    REQUIRE(!main.contains(QStringLiteral("id: outgoingSnapshotTimer")));
    REQUIRE(main.contains(QStringLiteral("appSyncController.notifyLocalContentChanged()")));
}

TEST_CASE("QML: Main coalesces in-flight outgoing snapshots", "[qml][sync][performance]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(!main.contains(QStringLiteral("property bool outgoingSnapshotInFlight: false")));
    REQUIRE(!main.contains(QStringLiteral("property bool outgoingSnapshotPending: false")));
    REQUIRE(!main.contains(QStringLiteral("function sendLocalSnapshotCoalesced(full, reason)")));
    REQUIRE(!main.contains(QStringLiteral("function suppressOutgoingAfterRemoteApply(reason)")));
    REQUIRE(!main.contains(QStringLiteral("property int realtimeSnapshotMinIntervalMs: 280")));
    REQUIRE(!main.contains(QStringLiteral("id: outgoingSnapshotRateLimitTimer")));
    REQUIRE(main.contains(QStringLiteral("function requestManualSync()")));
    REQUIRE(main.contains(QStringLiteral("appSyncController.requestManualSync()")));
}
