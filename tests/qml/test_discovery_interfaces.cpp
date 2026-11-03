#include <catch2/catch_test_macros.hpp>

#include "network/discovery_interfaces.hpp"

using zinc::network::DiscoveryInterface;
using zinc::network::select_discovery_interfaces;

namespace {
DiscoveryInterface wifi() {
    DiscoveryInterface iface;
    iface.index = 4;
    iface.name = QStringLiteral("en0");
    iface.up = true;
    iface.running = true;
    iface.can_multicast = true;
    iface.ipv4 = {QHostAddress(QStringLiteral("192.168.1.20"))};
    iface.broadcasts = {QHostAddress(QStringLiteral("192.168.1.255"))};
    return iface;
}
}

TEST_CASE("Discovery uses Wi-Fi and skips cellular, VPN and loopback interfaces", "[sync][discovery-interfaces]") {
    auto cellular = wifi();
    cellular.index = 2;
    cellular.name = QStringLiteral("pdp_ip0");
    cellular.point_to_point = true;
    cellular.broadcasts = {};
    auto tunnel = wifi();
    tunnel.index = 9;
    tunnel.name = QStringLiteral("utun3");
    tunnel.point_to_point = true;
    auto loopback = wifi();
    loopback.index = 1;
    loopback.name = QStringLiteral("lo0");
    loopback.loopback = true;
    auto down = wifi();
    down.index = 7;
    down.running = false;
    auto ipv6_only = wifi();
    ipv6_only.index = 8;
    ipv6_only.name = QStringLiteral("awdl0");
    ipv6_only.ipv4 = {};

    const auto selected = select_discovery_interfaces({cellular, tunnel, loopback, wifi(), down, ipv6_only});

    REQUIRE(selected.size() == 1);
    REQUIRE(selected.front().name == QStringLiteral("en0"));
}

TEST_CASE("Discovery keeps broadcast-only interfaces for directed broadcast", "[sync][discovery-interfaces]") {
    auto no_multicast = wifi();
    no_multicast.can_multicast = false;

    const auto selected = select_discovery_interfaces({no_multicast});

    REQUIRE(selected.size() == 1);
    REQUIRE(selected.front().broadcasts.size() == 1);
    REQUIRE(selected.front().broadcasts.front() == QHostAddress(QStringLiteral("192.168.1.255")));
}

TEST_CASE("Discovery finds no interfaces when only cellular is up", "[sync][discovery-interfaces]") {
    auto cellular = wifi();
    cellular.point_to_point = true;
    cellular.broadcasts = {};

    REQUIRE(select_discovery_interfaces({cellular}).empty());
}
