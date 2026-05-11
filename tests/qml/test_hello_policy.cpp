#include <catch2/catch_test_macros.hpp>

#include "network/hello_policy.hpp"

using zinc::Uuid;
using zinc::network::HelloDecisionKind;
using zinc::network::client_versions_match;
using zinc::network::decide_hello;

TEST_CASE("HelloPolicy: disconnect self", "[qml][sync]") {
    const auto deviceId = Uuid::generate();
    const auto decision = decide_hello(deviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       Uuid::generate(),
                                       false,
                                       deviceId,
                                       QStringLiteral("Shared Notes"),
                                       16);
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectSelf);
}

TEST_CASE("HelloPolicy: identity mismatch for expected peer", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto remotePeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       expectedPeerId,
                                       false,
                                       remotePeerId,
                                       QStringLiteral("Shared Notes"),
                                       16);
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectIdentityMismatch);
}

TEST_CASE("HelloPolicy: workspace mismatch for expected peer when normalized names differ", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       expectedPeerId,
                                       false,
                                       expectedPeerId,
                                       QStringLiteral("Other Workspace"),
                                       16);
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectWorkspaceMismatch);
}

TEST_CASE("HelloPolicy: allow pairing bootstrap when rekey is allowed", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto placeholderId = Uuid::generate();
    const auto remoteId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       placeholderId,
                                       true,
                                       remoteId,
                                       QString(),
                                       16);
    REQUIRE(decision.kind == HelloDecisionKind::AcceptPairingBootstrap);
}

TEST_CASE("HelloPolicy: normalized workspace names match", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       expectedPeerId,
                                       false,
                                       expectedPeerId,
                                       QStringLiteral("  shared   notes  "),
                                       16);
    REQUIRE(decision.kind == HelloDecisionKind::Accept);
}

TEST_CASE("HelloPolicy: schema mismatch blocks sync", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       expectedPeerId,
                                       false,
                                       expectedPeerId,
                                       QStringLiteral("Shared Notes"),
                                       15);
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectSchemaMismatch);
}

TEST_CASE("HelloPolicy: missing schema blocks sync", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       16,
                                       expectedPeerId,
                                       false,
                                       expectedPeerId,
                                       QStringLiteral("Shared Notes"),
                                       -1);
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectSchemaMismatch);
}

TEST_CASE("HelloPolicy: client version mismatch is detectable without blocking decision", "[qml][sync]") {
    REQUIRE(client_versions_match(QStringLiteral("1.1.0"), QStringLiteral(" 1.1.0 ")));
    REQUIRE_FALSE(client_versions_match(QStringLiteral("1.1.0"), QStringLiteral("1.2.0")));
    REQUIRE_FALSE(client_versions_match(QStringLiteral("1.1.0"), QString()));
}
