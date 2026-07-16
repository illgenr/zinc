#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>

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
