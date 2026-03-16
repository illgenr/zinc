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

bool handlerBuffersIncoming(const QString& qml, const QString& handlerName,
                            const QString& bufferProperty) {
    const auto marker = QStringLiteral("function ") + handlerName + QStringLiteral("(");
    const auto markerPos = qml.indexOf(marker);
    if (markerPos < 0) return false;
    const auto local = qml.mid(markerPos, 800);
    return local.contains(QStringLiteral("root.") + bufferProperty + QStringLiteral(".push(")) &&
           local.contains(QStringLiteral("incomingSnapshotCoalesceTimer.start()"));
}

} // namespace

TEST_CASE("QML: Main relays incoming snapshots after applying updates", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(handlerBuffersIncoming(main, QStringLiteral("onAttachmentSnapshotReceivedAttachments"),
                                   QStringLiteral("_pendingIncomingAttachments")));
    REQUIRE(handlerBuffersIncoming(main, QStringLiteral("onPageSnapshotReceivedPages"),
                                   QStringLiteral("_pendingIncomingPages")));
    REQUIRE(handlerBuffersIncoming(main, QStringLiteral("onDeletedPageSnapshotReceivedPages"),
                                   QStringLiteral("_pendingIncomingDeletedPages")));
    REQUIRE(handlerBuffersIncoming(main, QStringLiteral("onNotebookSnapshotReceivedNotebooks"),
                                   QStringLiteral("_pendingIncomingNotebooks")));
    REQUIRE(handlerBuffersIncoming(main, QStringLiteral("onDeletedNotebookSnapshotReceivedNotebooks"),
                                   QStringLiteral("_pendingIncomingDeletedNotebooks")));
    REQUIRE(handlerBuffersIncoming(main, QStringLiteral("onBlockSnapshotReceivedBlocks"),
                                   QStringLiteral("_pendingIncomingBlocks")));

    const auto flushPos = main.indexOf(QStringLiteral("function flushPendingIncomingSnapshots()"));
    REQUIRE(flushPos >= 0);
    const auto flushBlock = main.mid(flushPos, 3000);
    REQUIRE(flushBlock.contains(QStringLiteral("DataStore.applyPageUpdates(")));
    REQUIRE(flushBlock.contains(QStringLiteral("DataStore.applyDeletedPageUpdates(")));
    REQUIRE(flushBlock.contains(QStringLiteral("DataStore.applyAttachmentUpdates(")));
    REQUIRE(flushBlock.contains(QStringLiteral("DataStore.applyBlockUpdates(")));
    REQUIRE(flushBlock.contains(QStringLiteral("root.scheduleOutgoingSnapshot()")));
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
    REQUIRE(main.contains(QStringLiteral("pageTitle: currentPage ? root.displayPageTitle(currentPage.id, currentPage.title) : \"\"")));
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

    REQUIRE(main.contains(QStringLiteral("function onPeerDiscovered(deviceId, deviceName, workspaceId, host, port)")));
    REQUIRE(main.contains(QStringLiteral("function onPeerHelloReceived(deviceId, deviceName, workspaceName, host, port)")));
    REQUIRE(main.contains(QStringLiteral("DataStore.setPairedDeviceName(deviceId, deviceName)")));
}

TEST_CASE("QML: Main approves pairing bootstrap after acceptance", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("onManualDeviceAddRequested: function(host, port, deviceId, deviceName)")));
    REQUIRE(main.contains(QStringLiteral("peerDeviceId: deviceId ? deviceId : \"\"")));
    REQUIRE(main.contains(QStringLiteral("peerDeviceName: deviceName ? deviceName : \"\"")));
    REQUIRE(main.contains(QStringLiteral("function onPairingResponseReceived(deviceId, accepted, reason, workspaceId)")));
    REQUIRE(main.contains(QStringLiteral("appSyncController.approvePeer(deviceId, true)")));
}

TEST_CASE("QML: Main can suppress repair prompts until manual retry", "[qml][sync][devices]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var repairRejectedByDeviceId: ({})")));
    REQUIRE(main.contains(QStringLiteral("function rejectRepairUntilManual(deviceId)")));
    REQUIRE(main.contains(QStringLiteral("function clearRepairRejection(deviceId)")));
    REQUIRE(main.contains(QStringLiteral("function adoptPeerWorkspaceAndRepair(deviceId, workspaceName)")));
    REQUIRE(main.contains(QStringLiteral("if (isRepairRejected(deviceId))")));
    REQUIRE(main.contains(QStringLiteral("if (isRepairRejected(id)) {")));
    REQUIRE(main.contains(QStringLiteral("text: \"Close\"")));
    REQUIRE(main.contains(QStringLiteral("text: \"Use Peer Workspace\"")));
    REQUIRE(main.contains(QStringLiteral("id: repairDetailsScroll")));
    REQUIRE(main.contains(QStringLiteral("rejectRepairUntilManual(repairRequiredDialog.pairedDeviceId)")));
    REQUIRE(main.contains(QStringLiteral("adoptPeerWorkspaceAndRepair(")));
}

TEST_CASE("QML: Main coalesces incoming snapshots before applying", "[qml][sync][performance]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var _pendingIncomingPages: []")));
    REQUIRE(main.contains(QStringLiteral("property var _pendingIncomingDeletedPages: []")));
    REQUIRE(main.contains(QStringLiteral("property var _pendingIncomingNotebooks: []")));
    REQUIRE(main.contains(QStringLiteral("property var _pendingIncomingDeletedNotebooks: []")));
    REQUIRE(main.contains(QStringLiteral("property var _pendingIncomingAttachments: []")));
    REQUIRE(main.contains(QStringLiteral("property var _pendingIncomingBlocks: []")));
    REQUIRE(main.contains(QStringLiteral("id: incomingSnapshotCoalesceTimer")));
    REQUIRE(main.contains(QStringLiteral("function flushPendingIncomingSnapshots()")));

    const auto flushPos = main.indexOf(QStringLiteral("function flushPendingIncomingSnapshots()"));
    REQUIRE(flushPos >= 0);
    const auto flushBlock = main.mid(flushPos, 3000);
    REQUIRE(flushBlock.contains(QStringLiteral("root.suppressOutgoingSnapshots++")));
    REQUIRE(flushBlock.contains(QStringLiteral("root.suppressOutgoingSnapshots--")));
    REQUIRE(flushBlock.contains(QStringLiteral("root.suppressOutgoingAfterRemoteApply(")));
}

TEST_CASE("QML: Main debounces realtime outgoing snapshots", "[qml][sync][performance]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property int realtimeSnapshotDebounceMs: 75")));
    REQUIRE(main.contains(QStringLiteral("property int fallbackSnapshotDebounceMs: 200")));
    REQUIRE(main.contains(QStringLiteral("interval: root.bothAutoSyncEnabled ? root.realtimeSnapshotDebounceMs : root.fallbackSnapshotDebounceMs")));
}

TEST_CASE("QML: Main coalesces in-flight outgoing snapshots", "[qml][sync][performance]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property bool outgoingSnapshotInFlight: false")));
    REQUIRE(main.contains(QStringLiteral("property bool outgoingSnapshotPending: false")));
    REQUIRE(main.contains(QStringLiteral("function sendLocalSnapshotCoalesced(full, reason)")));
    REQUIRE(main.contains(QStringLiteral("root.sendLocalSnapshotCoalesced(false, \"timer\")")));
    REQUIRE(main.contains(QStringLiteral("root.sendLocalSnapshotCoalesced(false, \"peer-connected-delta\")")));
    REQUIRE(main.contains(QStringLiteral("property int remoteEchoSuppressMs: 900")));
    REQUIRE(main.contains(QStringLiteral("function suppressOutgoingAfterRemoteApply(reason)")));
    REQUIRE(main.contains(QStringLiteral("remoteEchoRemainMs=")));
    REQUIRE(main.contains(QStringLiteral("property int realtimeSnapshotMinIntervalMs: 280")));
    REQUIRE(main.contains(QStringLiteral("id: outgoingSnapshotRateLimitTimer")));
    REQUIRE(main.contains(QStringLiteral("coalesce outgoing snapshot rate-limited")));
}
