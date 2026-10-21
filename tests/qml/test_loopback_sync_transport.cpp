#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QScopeGuard>

#include "crypto/keys.hpp"
#include "network/loopback_sync_transport.hpp"
#include "network/sync_manager.hpp"

namespace {

bool spinUntil(const std::function<bool()>& predicate, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return true;
}

} // namespace

TEST_CASE("LoopbackSyncTransport: connects managers and delivers snapshots", "[qml][sync]") {
    qRegisterMetaType<zinc::Uuid>("zinc::Uuid");
    zinc::network::LoopbackSyncTransport transport;

    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.attachLoopbackTransport(&transport);
    b.attachLoopbackTransport(&transport);
    a.initialize(zinc::crypto::generate_keypair(), QStringLiteral("workspace"), QStringLiteral("A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), QStringLiteral("workspace"), QStringLiteral("B"), deviceB);

    REQUIRE(a.start());
    REQUIRE(b.start());

    QSignalSpy connectedA(&a, &zinc::network::SyncManager::peerConnected);
    QSignalSpy connectedB(&b, &zinc::network::SyncManager::peerConnected);
    REQUIRE(transport.connectPeers(deviceA, deviceB));
    REQUIRE(spinUntil([&]() { return connectedA.count() == 1 && connectedB.count() == 1; }, 1000));
    REQUIRE(a.connectedPeerCount() == 1);
    REQUIRE(b.connectedPeerCount() == 1);

    QSignalSpy snapshotSpy(&b, &zinc::network::SyncManager::pageSnapshotReceived);
    const auto bytes = QJsonDocument(QJsonObject{
        {QStringLiteral("pages"), QJsonArray{}},
    }).toJson(QJsonDocument::Compact);
    a.sendPageSnapshot(std::vector<uint8_t>(bytes.begin(), bytes.end()));

    REQUIRE(spinUntil([&]() { return snapshotSpy.count() == 1; }, 1000));
    REQUIRE(snapshotSpy.at(0).at(1).toJsonObject().isEmpty());
    REQUIRE(snapshotSpy.at(0).at(2).value<zinc::Uuid>() == deviceA);
    REQUIRE(snapshotSpy.at(0).at(3).toString() == QStringLiteral("A"));
}


TEST_CASE("LoopbackSyncTransport: stopped sessions discard queued payloads after reconnect", "[workspace][qml][sync][transport-session]") {
    zinc::network::LoopbackSyncTransport transport;
    zinc::network::SyncManager a, b;
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();
    a.attachLoopbackTransport(&transport);
    b.attachLoopbackTransport(&transport);
    a.initialize(zinc::crypto::generate_keypair(), "workspace", "A", deviceA);
    b.initialize(zinc::crypto::generate_keypair(), "workspace", "B", deviceB);
    REQUIRE(a.start());
    REQUIRE(b.start());
    REQUIRE(transport.connectPeers(deviceA, deviceB));
    REQUIRE(spinUntil([&] { return a.connectedPeerCount() == 1 && b.connectedPeerCount() == 1; }, 1000));
    QSignalSpy snapshots(&b, &zinc::network::SyncManager::pageSnapshotReceived);
    const QByteArray oldPayload = "old workspace payload";
    a.sendPageSnapshot(std::vector<uint8_t>(oldPayload.begin(), oldPayload.end()));
    b.stop();
    REQUIRE_FALSE(transport.isConnected(deviceA, deviceB));
    REQUIRE(b.start());
    REQUIRE(transport.connectPeers(deviceA, deviceB));
    const QByteArray currentPayload = "current workspace payload";
    a.sendPageSnapshot(std::vector<uint8_t>(currentPayload.begin(), currentPayload.end()));
    REQUIRE(spinUntil([&] { return !snapshots.isEmpty(); }, 1000));
    QCoreApplication::processEvents();
    REQUIRE(snapshots.count() == 1);
    REQUIRE(snapshots.at(0).at(0).toByteArray() == currentPayload);
}

TEST_CASE("SyncManager: stop releases sessions even before the listener starts", "[workspace][qml][sync][transport-session]") {
    const auto stopSender = GENERATE(false, true);
    zinc::network::LoopbackSyncTransport transport;
    zinc::network::SyncManager a, b;
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();
    a.attachLoopbackTransport(&transport);
    b.attachLoopbackTransport(&transport);
    a.initialize(zinc::crypto::generate_keypair(), "workspace", "A", deviceA);
    b.initialize(zinc::crypto::generate_keypair(), "workspace", "B", deviceB);
    QSignalSpy connected(&b, &zinc::network::SyncManager::peerConnected);
    REQUIRE(transport.connectPeers(deviceA, deviceB));
    if (stopSender) a.stop(); else b.stop();
    QCoreApplication::processEvents();
    REQUIRE(connected.isEmpty());
    REQUIRE(b.connectedPeerCount() == 0);
    REQUIRE_FALSE(transport.connectPeers(deviceA, deviceB));
}

TEST_CASE("LoopbackSyncTransport: disconnect retires the peer without clearing a fresh connection", "[workspace][qml][sync][transport-session]") {
    const bool reconnect = GENERATE(false, true);
    const bool stop = GENERATE(false, true);
    zinc::network::LoopbackSyncTransport transport;
    zinc::network::SyncManager a, b;
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();
    a.attachLoopbackTransport(&transport);
    b.attachLoopbackTransport(&transport);
    a.initialize(zinc::crypto::generate_keypair(), "workspace", "A", deviceA);
    b.initialize(zinc::crypto::generate_keypair(), "workspace", "B", deviceB);
    REQUIRE(a.start());
    REQUIRE(b.start());
    REQUIRE(transport.connectPeers(deviceA, deviceB));
    REQUIRE(spinUntil([&] { return a.connectedPeerCount() == 1 && b.connectedPeerCount() == 1; }, 1000));
    QSignalSpy disconnected(&b, &zinc::network::SyncManager::peerDisconnected);
    QSignalSpy snapshots(&b, &zinc::network::SyncManager::pageSnapshotReceived);
    if (stop) a.stop(); else transport.disconnectPeers(deviceA, deviceB);
    REQUIRE_FALSE(transport.isConnected(deviceA, deviceB));
    if (reconnect) {
        if (stop) REQUIRE(a.start());
        REQUIRE(transport.connectPeers(deviceA, deviceB));
    }
    QCoreApplication::processEvents();
    REQUIRE(b.connectedPeerCount() == (reconnect ? 1 : 0));
    REQUIRE(b.isPeerConnected(deviceA) == reconnect);
    REQUIRE(disconnected.count() == (reconnect ? 0 : 1));
    const QByteArray payload = "fresh payload";
    a.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    QCoreApplication::processEvents();
    REQUIRE(snapshots.count() == (reconnect ? 1 : 0));
}


TEST_CASE("Document channel negotiates bounded encrypted delivery without changing note sync", "[workspace][sync][document-channel]") {
    const bool supported = GENERATE(false, true);
    const bool receiptSupport = GENERATE(false, true);
    const bool offerSupport = GENERATE(false, true);
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qRegisterMetaType<zinc::Uuid>("zinc::Uuid");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();
    zinc::network::SyncManager a, b;
    a.initialize(zinc::crypto::generate_keypair(), "workspace", "A", deviceA);
    b.initialize(zinc::crypto::generate_keypair(), "workspace", "B", deviceB);
    REQUIRE(a.setDocumentTransferEnabled(true));
    REQUIRE(b.setDocumentTransferEnabled(supported));
    REQUIRE(a.setDocumentReceiptsEnabled(true));
    REQUIRE(b.setDocumentReceiptsEnabled(receiptSupport));
    REQUIRE(a.setDocumentOffersEnabled(true));
    REQUIRE(b.setDocumentOffersEnabled(offerSupport));
    REQUIRE(a.setDocumentTombstonesEnabled(true));
    REQUIRE(b.setDocumentTombstonesEnabled(offerSupport));
    REQUIRE(a.setDocumentChunksEnabled(true));
    REQUIRE(b.setDocumentChunksEnabled(receiptSupport));
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired, &b,
                     [&](const zinc::Uuid& id) { b.approvePeer(id, true); });
    QSignalSpy helloA(&a, &zinc::network::SyncManager::peerHelloReceived);
    QSignalSpy helloB(&b, &zinc::network::SyncManager::peerHelloReceived);
    QSignalSpy documents(&b, &zinc::network::SyncManager::documentPayloadReceived);
    QSignalSpy offers(&b, &zinc::network::SyncManager::documentOfferReceived);
    QSignalSpy chunks(&b, &zinc::network::SyncManager::documentChunkReceived);
    QSignalSpy receipts(&b, &zinc::network::SyncManager::documentReceiptReceived);
    QSignalSpy snapshots(&b, &zinc::network::SyncManager::pageSnapshotReceived);
    REQUIRE(a.start());
    REQUIRE(b.start());
    REQUIRE_FALSE(a.setDocumentTransferEnabled(false));
    REQUIRE_FALSE(a.setDocumentReceiptsEnabled(false));
    REQUIRE_FALSE(a.setDocumentOffersEnabled(false));
    REQUIRE_FALSE(a.setDocumentTombstonesEnabled(false));
    REQUIRE_FALSE(a.sendDocumentOffer(deviceB, "before hello"));
    REQUIRE_FALSE(a.setDocumentChunksEnabled(false));
    REQUIRE_FALSE(a.sendDocumentChunk(deviceB, "before hello"));
    REQUIRE_FALSE(a.sendDocumentPayload(deviceB, "before hello"));
    a.connectToEndpoint(deviceB, QHostAddress::LocalHost, b.listeningPort());
    REQUIRE(spinUntil([&] { return !helloA.isEmpty() && !helloB.isEmpty()
        && a.isPeerConnected(deviceB) && b.isPeerConnected(deviceA); }, 5000));
    REQUIRE(a.peerSupportsDocuments(deviceB) == supported);
    REQUIRE(b.peerSupportsDocuments(deviceA) == supported);
    REQUIRE(a.peerSupportsDocumentReceipts(deviceB) == (supported && receiptSupport));
    REQUIRE(a.peerSupportsDocumentChunks(deviceB) == (supported && receiptSupport));
    REQUIRE(a.peerSupportsDocumentOffers(deviceB) == (supported && receiptSupport && offerSupport));
    REQUIRE(a.peerSupportsDocumentTombstones(deviceB) == (supported && receiptSupport && offerSupport));
    REQUIRE_FALSE(a.sendDocumentOffer(deviceB, {}));
    REQUIRE_FALSE(a.sendDocumentOffer(deviceB, QByteArray(1025, 'x')));
    REQUIRE(a.sendDocumentOffer(deviceB, "bounded offer") == (supported && receiptSupport && offerSupport));
    if (supported && receiptSupport && offerSupport) {
        REQUIRE(spinUntil([&] { return offers.size() == 1; }, 5000));
        REQUIRE(offers.first()[1].toByteArray() == "bounded offer");
    }
    REQUIRE_FALSE(a.sendDocumentChunk(deviceB, {}));
    REQUIRE_FALSE(a.sendDocumentChunk(deviceB, QByteArray(zinc::network::SyncManager::MAX_DOCUMENT_CHUNK_MESSAGE_BYTES + 1, 'x')));
    REQUIRE(a.sendDocumentChunk(deviceB, "bounded chunk") == (supported && receiptSupport));
    if (supported && receiptSupport) {
        REQUIRE(spinUntil([&] { return chunks.size() == 1; }, 5000));
        REQUIRE(chunks.first()[1].toByteArray() == "bounded chunk");
    }
    REQUIRE(b.peerSupportsDocumentReceipts(deviceA) == (supported && receiptSupport));
    REQUIRE_FALSE(a.sendDocumentReceipt(deviceB, {}));
    REQUIRE_FALSE(a.sendDocumentReceipt(deviceB, QByteArray(1025, 'x')));
    REQUIRE_FALSE(a.sendDocumentReceipt(zinc::Uuid::generate(), "{}"));
    REQUIRE(a.sendDocumentReceipt(deviceB, "{}") == (supported && receiptSupport));
    if (supported && receiptSupport) {
        REQUIRE(spinUntil([&] { return receipts.size() == 1; }, 5000));
        REQUIRE(receipts.first()[1].toByteArray() == "{}");
    }
    REQUIRE_FALSE(a.sendDocumentPayload(zinc::Uuid::generate(), "unknown peer"));
    REQUIRE_FALSE(a.sendDocumentPayload(deviceB, {}));
    REQUIRE_FALSE(a.sendDocumentPayload(deviceB, QByteArray(512 * 1024 + 1, 'x')));
    const QByteArray payload("binary\0document\xff", 17);
    REQUIRE(a.sendDocumentPayload(deviceB, payload) == supported);
    const QByteArray notes = R"({"pages":[]})";
    a.sendPageSnapshot(std::vector<uint8_t>(notes.begin(), notes.end()));
    REQUIRE(spinUntil([&] { return snapshots.count() == 1; }, 5000));
    REQUIRE(snapshots.at(0).at(0).toByteArray() == notes);
    REQUIRE(documents.count() == (supported ? 1 : 0));
    if (supported) {
        REQUIRE(documents.at(0).at(0).value<zinc::Uuid>() == deviceA);
        REQUIRE(documents.at(0).at(1).toByteArray() == payload);
        REQUIRE(a.sendDocumentPayload(deviceB, QByteArray(512 * 1024, 'x')));
        REQUIRE(spinUntil([&] { return documents.count() == 2; }, 5000));
        REQUIRE(documents.at(1).at(1).toByteArray().size() == 512 * 1024);
        REQUIRE(a.sendDocumentPayload(deviceB, "retired workspace"));
    }
    b.stop();
    REQUIRE_FALSE(b.peerSupportsDocuments(deviceA));
    REQUIRE_FALSE(b.peerSupportsDocumentOffers(deviceA));
    REQUIRE_FALSE(b.peerSupportsDocumentTombstones(deviceA));
    REQUIRE_FALSE(b.peerSupportsDocumentChunks(deviceA));
    REQUIRE(b.setDocumentTransferEnabled(true));
    REQUIRE(b.start());
    QCoreApplication::processEvents();
    REQUIRE(documents.count() == (supported ? 2 : 0));
    REQUIRE_FALSE(b.sendDocumentPayload(deviceA, "disconnected"));
}


TEST_CASE("Document channel rejects unnegotiated oversized and pairing traffic", "[workspace][sync][document-channel]") {
    qRegisterMetaType<zinc::Uuid>("zinc::Uuid");
    const int capability = GENERATE(0, 1, 2, 3, 4, 5);
    const int mode = GENERATE(0, 1, 2, 3); // approved, unapproved, pairing-only, locally disabled
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    const auto localId = zinc::Uuid::generate();
    const auto remoteId = zinc::Uuid::generate();
    zinc::network::SyncManager manager;
    manager.initialize(zinc::crypto::generate_keypair(), "workspace", "local", localId);
    REQUIRE(manager.setDocumentTransferEnabled(mode != 3));
    REQUIRE(manager.setDocumentReceiptsEnabled(true));
    REQUIRE(manager.setDocumentOffersEnabled(true));
    REQUIRE(manager.setDocumentChunksEnabled(true));
    manager.setTrustedPeerIds({remoteId});
    QObject::connect(&manager, &zinc::network::SyncManager::peerApprovalRequired, &manager,
                     [&](const zinc::Uuid& id) { if (mode != 1) manager.approvePeer(id, true); });
    QSignalSpy offers(&manager, &zinc::network::SyncManager::documentOfferReceived);
    QSignalSpy chunks(&manager, &zinc::network::SyncManager::documentChunkReceived);
    QSignalSpy receipts(&manager, &zinc::network::SyncManager::documentReceiptReceived);
    QSignalSpy documents(&manager, &zinc::network::SyncManager::documentPayloadReceived);
    QSignalSpy snapshots(&manager, &zinc::network::SyncManager::pageSnapshotReceived);
    QSignalSpy hello(&manager, &zinc::network::SyncManager::peerHelloReceived);
    REQUIRE(manager.start());
    zinc::network::Connection remote;
    QJsonObject advertisedHello;
    QObject::connect(&remote, &zinc::network::Connection::messageReceived, &remote,
                     [&](zinc::network::MessageType type, const std::vector<uint8_t>& bytes) {
        if (type == zinc::network::MessageType::Hello)
            advertisedHello = QJsonDocument::fromJson(QByteArray(
                reinterpret_cast<const char*>(bytes.data()), int(bytes.size()))).object();
    });
    remote.connectToPeer(QHostAddress::LocalHost, manager.listeningPort(), zinc::crypto::generate_keypair());
    REQUIRE(spinUntil([&] { return remote.isConnected() && !advertisedHello.isEmpty(); }, 5000));
    REQUIRE(advertisedHello.contains("documentProtocol") == (mode != 3));
    if (mode != 3) REQUIRE(advertisedHello.value("documentProtocol").toInt() == 1);
    const auto send = [&](zinc::network::MessageType type, const QByteArray& bytes) {
        REQUIRE(remote.send(type, std::vector<uint8_t>(bytes.begin(), bytes.end())).is_ok());
    };
    send(zinc::network::MessageType::DocumentOffer, "before hello");
    send(zinc::network::MessageType::DocumentChunk, "before hello");
    send(zinc::network::MessageType::DocumentReceipt, "before hello");
    send(zinc::network::MessageType::DocumentPayload, "before hello");
    QJsonObject metadata{{"id", QString::fromStdString(remoteId.to_string())},
        {"ws", "workspace"}, {"name", "raw peer"}, {"dbSchemaVersion", advertisedHello.value("dbSchemaVersion")},
        {"pairingOnly", mode == 2}};
    metadata.insert("documentOffers", 1);
    metadata.insert("documentChunks", 1);
    metadata.insert("documentReceipts", "1"); // A string must never negotiate numeric receipt version 1.
    if (capability == 1) metadata.insert("documentProtocol", 1);
    if (capability == 2) metadata.insert("documentProtocol", 2);
    if (capability == 3) metadata.insert("documentProtocol", "1");
    if (capability == 4) metadata.insert("documentProtocol", true);
    if (capability == 5) metadata.insert("documentProtocol", 1.5);
    send(zinc::network::MessageType::Hello, QJsonDocument(metadata).toJson(QJsonDocument::Compact));
    REQUIRE(spinUntil([&] { return !hello.isEmpty(); }, 5000));
    const bool negotiated = capability == 1 && mode == 0;
    REQUIRE(manager.peerSupportsDocuments(remoteId) == negotiated);
    REQUIRE_FALSE(manager.peerSupportsDocumentReceipts(remoteId));
    REQUIRE_FALSE(manager.peerSupportsDocumentOffers(remoteId));
    REQUIRE_FALSE(manager.sendDocumentOffer(remoteId, "{}"));
    send(zinc::network::MessageType::DocumentOffer, "{}");
    REQUIRE_FALSE(manager.peerSupportsDocumentChunks(remoteId));
    REQUIRE_FALSE(manager.sendDocumentChunk(remoteId, "{}"));
    send(zinc::network::MessageType::DocumentChunk, "{}");
    REQUIRE_FALSE(manager.sendDocumentReceipt(remoteId, "{}"));
    send(zinc::network::MessageType::DocumentReceipt, "{}");
    REQUIRE(manager.sendDocumentPayload(remoteId, "outbound document") == negotiated);
    send(zinc::network::MessageType::DocumentPayload, {});
    send(zinc::network::MessageType::DocumentPayload, QByteArray(512 * 1024 + 1, 'x'));
    send(zinc::network::MessageType::DocumentPayload, "actual document");
    send(zinc::network::MessageType::PagesSnapshot, R"({"pages":[]})");
    if (mode != 1 && mode != 2) {
        REQUIRE(spinUntil([&] { return snapshots.count() == 1; }, 5000));
    } else {
        // Pairing-only and not-yet-approved sessions do not deliver ordinary workspace snapshots.
        spinUntil([&] { return !documents.isEmpty() || !snapshots.isEmpty(); }, 100);
        REQUIRE(snapshots.isEmpty());
    }
    REQUIRE(receipts.isEmpty());
    REQUIRE(offers.isEmpty());
    REQUIRE(chunks.isEmpty());
    REQUIRE(documents.count() == (negotiated ? 1 : 0));
    if (negotiated) REQUIRE(documents.at(0).at(1).toByteArray() == "actual document");
}
