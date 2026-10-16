#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>
#include <QUdpSocket>

#include "network/discovery_datagram.hpp"
#include "network/udp_discovery_backend.hpp"

namespace {
class ControlledDiscoveryBackend : public zinc::network::DiscoveryBackend {
public:
    zinc::Result<void, zinc::Error> start_advertising(const zinc::network::ServiceInfo&) override {
        return zinc::Result<void, zinc::Error>::ok();
    }
    void stop_advertising() override {}
    zinc::Result<void, zinc::Error> start_browsing() override {
        if (duringStart) duringStart();
        return zinc::Result<void, zinc::Error>::ok();
    }
    void stop_browsing() override {
        if (duringStop) duringStop();
    }
    std::function<void()> duringStop;
    std::function<void()> duringStart;
};
}

TEST_CASE("Discovery service rejects callbacks from retired browsing sessions", "[workspace][sync][discovery-session]") {
    auto backend = std::make_unique<ControlledDiscoveryBackend>();
    auto* source = backend.get();
    zinc::network::DiscoveryService service(std::move(backend), nullptr);
    QSignalSpy discovered(&service, &zinc::network::DiscoveryService::peerDiscovered);
    QSignalSpy updated(&service, &zinc::network::DiscoveryService::peerUpdated);
    QSignalSpy lost(&service, &zinc::network::DiscoveryService::peerLost);
    zinc::network::PeerInfo peer{};
    peer.device_id = zinc::Uuid::generate();
    peer.workspace_name = "Channel A";
    REQUIRE(service.startBrowsing());
    const auto oldDiscover = source->on_peer_discovered;
    const auto oldUpdate = source->on_peer_updated;
    const auto oldLose = source->on_peer_lost;
    oldDiscover(peer);
    REQUIRE(service.peerCount() == 1);
    source->duringStop = [&] { oldDiscover(peer); oldUpdate(peer); oldLose(peer.device_id); };
    service.stopBrowsing();
    source->duringStop = {};
    REQUIRE(service.peerCount() == 0);
    oldDiscover(peer);
    REQUIRE(service.peerCount() == 0);
    REQUIRE(discovered.count() == 1);
    REQUIRE(updated.count() == 0);
    REQUIRE(lost.count() == 0);
    REQUIRE(service.startBrowsing());
    peer.workspace_name = "Channel B";
    source->on_peer_discovered(peer);
    REQUIRE(service.peerCount() == 1);
    auto stale = peer;
    stale.workspace_name = "Channel A";
    oldUpdate(stale);
    oldLose(peer.device_id);
    stale.device_id = zinc::Uuid::generate();
    oldDiscover(stale);
    REQUIRE(service.peerCount() == 1);
    REQUIRE(service.peer(peer.device_id)->workspace_name == "Channel B");
    REQUIRE(discovered.count() == 2);
    REQUIRE(updated.count() == 0);
    REQUIRE(lost.count() == 0);
    peer.device_name = "Current peer";
    source->on_peer_updated(peer);
    REQUIRE(service.peer(peer.device_id)->device_name == "Current peer");
    source->on_peer_lost(peer.device_id);
    REQUIRE(service.peerCount() == 0);
    REQUIRE(updated.count() == 1);
    REQUIRE(lost.count() == 1);
    source->duringStop = {};
}

TEST_CASE("Discovery notifications cannot continue into a replacement browsing session", "[workspace][sync][discovery-session]") {
    const bool lost = GENERATE(false, true);
    auto backend = std::make_unique<ControlledDiscoveryBackend>();
    auto* source = backend.get();
    zinc::network::DiscoveryService service(std::move(backend), nullptr);
    zinc::network::PeerInfo peer{};
    peer.device_id = zinc::Uuid::generate();
    REQUIRE(service.startBrowsing());
    if (lost) source->on_peer_discovered(peer);
    QSignalSpy changes(&service, &zinc::network::DiscoveryService::peersChanged);
    const auto replace = [&] {
        service.stopBrowsing();
        REQUIRE(service.startBrowsing());
    };
    if (lost) {
        QObject::connect(&service, &zinc::network::DiscoveryService::peerLost, &service, replace);
        source->on_peer_lost(peer.device_id);
    } else {
        QObject::connect(&service, &zinc::network::DiscoveryService::peerDiscovered, &service, replace);
        source->on_peer_discovered(peer);
    }
    REQUIRE(service.isBrowsing());
    REQUIRE(service.peerCount() == 0);
    REQUIRE(changes.count() == 1); // Only stopBrowsing's reset belongs to this transition.
}

TEST_CASE("Discovery accepts synchronous startup callbacks without reviving a stopped session", "[workspace][sync][discovery-session]") {
    const bool stop = GENERATE(false, true);
    auto backend = std::make_unique<ControlledDiscoveryBackend>();
    auto* source = backend.get();
    zinc::network::DiscoveryService service(std::move(backend), nullptr);
    zinc::network::PeerInfo peer{};
    peer.device_id = zinc::Uuid::generate();
    source->duringStart = [&] { source->on_peer_discovered(peer); };
    QSignalSpy discovered(&service, &zinc::network::DiscoveryService::peerDiscovered);
    if (stop) QObject::connect(&service, &zinc::network::DiscoveryService::peerDiscovered,
                              &service, [&] { service.stopBrowsing(); });
    const auto started = service.startBrowsing();
    source->duringStart = {};
    REQUIRE(discovered.count() == 1);
    REQUIRE(started == !stop);
    REQUIRE(service.isBrowsing() == !stop);
    REQUIRE(service.peerCount() == (stop ? 0 : 1));
}

TEST_CASE("UDP discovery callback can stop or replace browsing without reading an old socket", "[workspace][sync][discovery-lifecycle]") {
    const bool restart = GENERATE(false, true);
    zinc::network::UdpDiscoveryBackend backend;
    QUdpSocket sender;
    REQUIRE(sender.bind(QHostAddress::LocalHost, quint16(0)));
    const auto bindLocally = [&] {
        auto* socket = backend.findChild<QUdpSocket*>();
        REQUIRE(socket);
        socket->close();
        REQUIRE(socket->bind(QHostAddress::LocalHost, quint16(0)));
        return socket->localPort();
    };
    REQUIRE(backend.start_browsing().is_ok());
    auto port = bindLocally();
    zinc::network::ServiceInfo info{};
    info.device_id = zinc::Uuid::generate();
    info.device_name = "Local discovery peer";
    info.workspace_name = "Channel A";
    info.port = 48123;
    info.protocol_version = zinc::network::DiscoveryService::PROTOCOL_VERSION;
    const auto firstId = info.device_id;
    std::vector<zinc::Uuid> discovered;
    backend.on_peer_discovered = [&](zinc::network::PeerInfo peer) {
        discovered.push_back(peer.device_id);
        if (peer.device_id != firstId) return;
        backend.stop_browsing();
        if (restart) {
            REQUIRE(backend.start_browsing().is_ok());
            port = bindLocally();
        }
    };
    const auto send = [&] {
        const auto bytes = zinc::network::encode_discovery_datagram(info);
        REQUIRE(sender.writeDatagram(bytes, QHostAddress::LocalHost, port) == bytes.size());
    };
    send();
    info.device_id = zinc::Uuid::generate();
    send(); // This pending announcement belongs to the socket the callback retires.
    QElapsedTimer timeout;
    timeout.start();
    while (discovered.empty() && timeout.elapsed() < 1000) QTest::qWait(10);
    REQUIRE(discovered.size() == 1);
    REQUIRE(discovered.front() == firstId);
    if (restart) {
        const auto currentId = zinc::Uuid::generate();
        info.device_id = currentId;
        info.workspace_name = "Channel B";
        send();
        timeout.restart();
        while (discovered.size() < 2 && timeout.elapsed() < 1000) QTest::qWait(10);
        REQUIRE(discovered.size() == 2);
        REQUIRE(discovered.back() == currentId);
    }
    backend.stop_browsing();
}
