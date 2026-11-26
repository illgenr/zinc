#include <catch2/catch_test_macros.hpp>

#include "network/network_ports.hpp"

#include <QScopeGuard>
#include <QUdpSocket>

using zinc::network::discovery_port;
using zinc::network::kDefaultDiscoveryPort;
using zinc::network::kDefaultSyncPort;
using zinc::network::parse_port;
using zinc::network::preferred_sync_port;

namespace {
// Sets an environment variable for one scope, restoring the previous value afterwards.
auto scopedEnv(const char* name, const QByteArray& value) {
    const bool wasSet = qEnvironmentVariableIsSet(name);
    const auto previous = qgetenv(name);
    qputenv(name, value);
    return qScopeGuard([=] {
        if (wasSet) qputenv(name, previous);
        else qunsetenv(name);
    });
}
} // namespace

TEST_CASE("parse_port accepts decimal ports and rejects everything else", "[network-ports]") {
    CHECK(parse_port(QStringLiteral("47777")) == quint16(47777));
    CHECK(parse_port(QStringLiteral(" 0 ")) == quint16(0));
    CHECK(parse_port(QStringLiteral("65535")) == quint16(65535));
    CHECK_FALSE(parse_port(QString()).has_value());
    CHECK_FALSE(parse_port(QStringLiteral("65536")).has_value());
    CHECK_FALSE(parse_port(QStringLiteral("-1")).has_value());
    CHECK_FALSE(parse_port(QStringLiteral("0x10")).has_value());
    CHECK_FALSE(parse_port(QStringLiteral("port")).has_value());
}

TEST_CASE("discovery_port reads ZINC_DISCOVERY_PORT and never returns zero", "[network-ports]") {
    {
        const auto env = scopedEnv("ZINC_DISCOVERY_PORT", "51234");
        CHECK(discovery_port() == 51234);
    }
    {
        // Peers can only find each other on a fixed port, so 0 falls back to the default.
        const auto env = scopedEnv("ZINC_DISCOVERY_PORT", "0");
        CHECK(discovery_port() == kDefaultDiscoveryPort);
    }
    {
        const auto env = scopedEnv("ZINC_DISCOVERY_PORT", "bogus");
        CHECK(discovery_port() == kDefaultDiscoveryPort);
    }
}

TEST_CASE("preferred_sync_port reads ZINC_SYNC_PORT and allows an ephemeral port", "[network-ports]") {
    {
        const auto env = scopedEnv("ZINC_SYNC_PORT", "0");
        CHECK(preferred_sync_port() == 0);
    }
    {
        const auto env = scopedEnv("ZINC_SYNC_PORT", "50001");
        CHECK(preferred_sync_port() == 50001);
    }
    {
        const auto env = scopedEnv("ZINC_SYNC_PORT", "");
        CHECK(preferred_sync_port() == kDefaultSyncPort);
    }
}

TEST_CASE("Test runs use their own discovery and sync ports", "[network-ports]") {
    // test_main.cpp gives each run a free UDP port, so a running Zinc or another test run
    // neither blocks nor hears this run's discovery traffic.
    REQUIRE(qEnvironmentVariableIsSet("ZINC_DISCOVERY_PORT"));
    CHECK(discovery_port() != kDefaultDiscoveryPort);
    CHECK(preferred_sync_port() == 0);
}
