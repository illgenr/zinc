#include <catch2/catch_test_macros.hpp>

#include "network/hello_policy.hpp"

using zinc::Uuid;
using zinc::network::HelloDecisionKind;
using zinc::network::decide_hello;

TEST_CASE("HelloPolicy: disconnect self", "[qml][sync]") {
    const auto deviceId = Uuid::generate();
    const auto decision = decide_hello(deviceId,
                                       QStringLiteral("Shared Notes"),
                                       Uuid::generate(),
                                       false,
                                       deviceId,
                                       QStringLiteral("Shared Notes"));
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectSelf);
}

TEST_CASE("HelloPolicy: identity mismatch for expected peer", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto remotePeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       expectedPeerId,
                                       false,
                                       remotePeerId,
                                       QStringLiteral("Shared Notes"));
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectIdentityMismatch);
}

TEST_CASE("HelloPolicy: workspace mismatch for expected peer when normalized names differ", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       expectedPeerId,
                                       false,
                                       expectedPeerId,
                                       QStringLiteral("Other Workspace"));
    REQUIRE(decision.kind == HelloDecisionKind::DisconnectWorkspaceMismatch);
}

TEST_CASE("HelloPolicy: allow pairing bootstrap when rekey is allowed", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto placeholderId = Uuid::generate();
    const auto remoteId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       placeholderId,
                                       true,
                                       remoteId,
                                       QString());
    REQUIRE(decision.kind == HelloDecisionKind::AcceptPairingBootstrap);
}

TEST_CASE("HelloPolicy: normalized workspace names match", "[qml][sync]") {
    const auto localDeviceId = Uuid::generate();
    const auto expectedPeerId = Uuid::generate();
    const auto decision = decide_hello(localDeviceId,
                                       QStringLiteral("Shared Notes"),
                                       expectedPeerId,
                                       false,
                                       expectedPeerId,
                                       QStringLiteral("  shared   notes  "));
    REQUIRE(decision.kind == HelloDecisionKind::Accept);
}
