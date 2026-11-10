#include <catch2/catch_test_macros.hpp>

#include "network/hello_policy.hpp"

using zinc::Uuid;
using zinc::network::HelloAccess;
using zinc::network::HelloDecisionKind;
using zinc::network::HelloWorkspaceReason;
using zinc::network::client_versions_match;
using zinc::network::decide_hello;
using zinc::network::generate_legacy_workspace_name;
using zinc::network::hello_workspace_for_peer;
using zinc::network::is_valid_legacy_workspace_name;

namespace {

struct HelloArgs {
    Uuid local = Uuid::generate();
    int local_schema = 16;
    Uuid expected = Uuid::generate();
    bool allow_rekey = false;
    Uuid remote = expected;
    int remote_schema = 16;
    bool trusted = true;
    bool pairing_only = false;
};

zinc::network::HelloDecision decide(const HelloArgs& a) {
    return decide_hello(a.local, a.local_schema, a.expected, a.allow_rekey,
                        a.remote, a.remote_schema, a.trusted, a.pairing_only);
}

} // namespace

TEST_CASE("HelloPolicy: disconnect self", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.remote = args.local;
    args.allow_rekey = true;
    REQUIRE(decide(args).kind == HelloDecisionKind::DisconnectSelf);
}

TEST_CASE("HelloPolicy: identity mismatch for expected peer", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.remote = Uuid::generate();
    REQUIRE(decide(args).kind == HelloDecisionKind::DisconnectIdentityMismatch);
}

TEST_CASE("HelloPolicy: rekey allows any remote identity", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.allow_rekey = true;
    args.remote = Uuid::generate();
    REQUIRE(decide(args).kind == HelloDecisionKind::Accept);
}

TEST_CASE("HelloPolicy: trusted peer syncs", "[qml][sync][hello-policy]") {
    const auto decision = decide(HelloArgs{});
    REQUIRE(decision.kind == HelloDecisionKind::Accept);
    REQUIRE(decision.access == HelloAccess::Sync);
}

TEST_CASE("HelloPolicy: untrusted peer needs approval", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.trusted = false;
    const auto decision = decide(args);
    REQUIRE(decision.kind == HelloDecisionKind::Accept);
    REQUIRE(decision.access == HelloAccess::NeedsApproval);
}

TEST_CASE("HelloPolicy: pairing-only connections never sync", "[qml][sync][hello-policy]") {
    for (const bool trusted : {true, false}) {
        HelloArgs args;
        args.trusted = trusted;
        args.pairing_only = true;
        const auto decision = decide(args);
        REQUIRE(decision.kind == HelloDecisionKind::Accept);
        REQUIRE(decision.access == HelloAccess::PairingOnly);
    }
}

TEST_CASE("HelloPolicy: schema mismatch blocks sync", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.remote_schema = 15;
    REQUIRE(decide(args).kind == HelloDecisionKind::DisconnectSchemaMismatch);
}

TEST_CASE("HelloPolicy: schema mismatch does not block pairing", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.remote_schema = 15;
    args.pairing_only = true;
    REQUIRE(decide(args).kind == HelloDecisionKind::Accept);
}

TEST_CASE("HelloPolicy: missing schema metadata does not block sync", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.remote_schema = -1;
    REQUIRE(decide(args).kind == HelloDecisionKind::Accept);
}

TEST_CASE("HelloPolicy: client version mismatch is detectable without blocking decision", "[qml][sync][hello-policy]") {
    REQUIRE(client_versions_match(QStringLiteral("1.1.0"), QStringLiteral(" 1.1.0 ")));
    REQUIRE_FALSE(client_versions_match(QStringLiteral("1.1.0"), QStringLiteral("1.2.0")));
    REQUIRE_FALSE(client_versions_match(QStringLiteral("1.1.0"), QString()));
}

TEST_CASE("HelloPolicy: outbound Hello to a known device echoes its last seen legacy name", "[qml][sync][hello-policy]") {
    const QString own = QStringLiteral("zinc-aaaa1111");
    REQUIRE(hello_workspace_for_peer(own, QStringLiteral("Phone Notes"), {}, true, false,
                                     HelloWorkspaceReason::OutboundToKnownPeer) == QStringLiteral("Phone Notes"));
    // Nothing stored yet: fall back to this device's own legacy name.
    REQUIRE(hello_workspace_for_peer(own, QStringLiteral("  "), {}, true, false,
                                     HelloWorkspaceReason::OutboundToKnownPeer) == own);
}

TEST_CASE("HelloPolicy: reply echoes a trusted legacy peer's name", "[qml][sync][hello-policy]") {
    const QString own = QStringLiteral("zinc-aaaa1111");
    REQUIRE(hello_workspace_for_peer(own, QStringLiteral("stale"), QStringLiteral(" Laptop Notes "), true, false,
                                     HelloWorkspaceReason::ReplyToHello) == QStringLiteral("Laptop Notes"));
}

TEST_CASE("HelloPolicy: reply sends own name to updated, untrusted or nameless peers", "[qml][sync][hello-policy]") {
    const QString own = QStringLiteral("zinc-aaaa1111");
    const QString theirs = QStringLiteral("Laptop Notes");
    // Updated peer: names are not compared, so nothing to echo.
    REQUIRE(hello_workspace_for_peer(own, theirs, theirs, true, true,
                                     HelloWorkspaceReason::ReplyToHello) == own);
    // Untrusted peer.
    REQUIRE(hello_workspace_for_peer(own, {}, theirs, false, false,
                                     HelloWorkspaceReason::ReplyToHello) == own);
    // A legacy pairing listener with no name; the value must never be empty.
    REQUIRE(hello_workspace_for_peer(own, {}, QString(), true, false,
                                     HelloWorkspaceReason::ReplyToHello) == own);
}

TEST_CASE("HelloPolicy: wait timeout sends own name", "[qml][sync][hello-policy]") {
    const QString own = QStringLiteral("zinc-aaaa1111");
    REQUIRE(hello_workspace_for_peer(own, QStringLiteral("stored"), {}, true, false,
                                     HelloWorkspaceReason::WaitTimedOut) == own);
}

TEST_CASE("HelloPolicy: generated legacy names are valid and distinct", "[qml][sync][hello-policy]") {
    const auto first = generate_legacy_workspace_name();
    const auto second = generate_legacy_workspace_name();
    REQUIRE(first.startsWith(QStringLiteral("zinc-")));
    REQUIRE(first.size() == 13);
    REQUIRE(is_valid_legacy_workspace_name(first));
    REQUIRE(first != second);
    REQUIRE_FALSE(is_valid_legacy_workspace_name(QStringLiteral("   ")));
}

TEST_CASE("HelloPolicy: first run adopts the name all paired devices agree on", "[qml][sync][hello-policy]") {
    using zinc::network::initial_legacy_workspace_name;
    REQUIRE(initial_legacy_workspace_name({QStringLiteral("Home"), QStringLiteral(" Home "), QString()}) ==
            QStringLiteral("Home"));
    const auto disagreeing = initial_legacy_workspace_name({QStringLiteral("Home"), QStringLiteral("Work")});
    REQUIRE(disagreeing.startsWith(QStringLiteral("zinc-")));
    REQUIRE(initial_legacy_workspace_name({}).startsWith(QStringLiteral("zinc-")));
}
