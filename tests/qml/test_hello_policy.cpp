#include <catch2/catch_test_macros.hpp>

#include "network/hello_policy.hpp"

using zinc::Uuid;
using zinc::network::HelloAccess;
using zinc::network::HelloDecisionKind;
using zinc::network::HelloWorkspaceReason;
using zinc::network::ClientVersionCompatibility;
using zinc::network::client_version_compatibility;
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
    QString local_version = QStringLiteral("2.4.1");
    QString remote_version = QStringLiteral("2.4.1");
};

zinc::network::HelloDecision decide(const HelloArgs& a) {
    return decide_hello(a.local, a.local_schema, a.expected, a.allow_rekey,
                        a.remote, a.remote_schema, a.trusted, a.pairing_only,
                        a.local_version, a.remote_version);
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

TEST_CASE("HelloPolicy: client versions compare by semantic version part", "[qml][sync][hello-policy]") {
    const auto compat = [](const char* local, const char* remote) {
        return client_version_compatibility(QString::fromLatin1(local), QString::fromLatin1(remote));
    };
    REQUIRE(compat("2.4.1", " 2.4.1 ") == ClientVersionCompatibility::Same);
    REQUIRE(compat("2.4.1", "2.4.0") == ClientVersionCompatibility::PatchDifference);
    REQUIRE(compat("2.4.1", "2.4.17") == ClientVersionCompatibility::PatchDifference);
    REQUIRE(compat("2.4.1", "2.3.9") == ClientVersionCompatibility::MinorDifference);
    REQUIRE(compat("2.4.1", "2.5.0") == ClientVersionCompatibility::MinorDifference);
    REQUIRE(compat("2.4.1", "3.0.0") == ClientVersionCompatibility::MajorDifference);
    REQUIRE(compat("2.4.1", "1.9.9") == ClientVersionCompatibility::MajorDifference);
    // Missing patch, a "v" prefix and pre-release/build suffixes still parse.
    REQUIRE(compat("2.4", "2.4.0") == ClientVersionCompatibility::Same);
    REQUIRE(compat("v2.4.1", "2.4.1-rc1") == ClientVersionCompatibility::Same);
    REQUIRE(compat("2.4.1", "2.4.2+build7") == ClientVersionCompatibility::PatchDifference);
}

TEST_CASE("HelloPolicy: unreadable client versions are unknown", "[qml][sync][hello-policy]") {
    REQUIRE(client_version_compatibility(QStringLiteral("2.4.1"), QString()) == ClientVersionCompatibility::Unknown);
    REQUIRE(client_version_compatibility(QString(), QStringLiteral("2.4.1")) == ClientVersionCompatibility::Unknown);
    REQUIRE(client_version_compatibility(QStringLiteral("2.4.1"), QStringLiteral("dev")) == ClientVersionCompatibility::Unknown);
    REQUIRE(client_version_compatibility(QStringLiteral("2.4.1"), QStringLiteral("2")) == ClientVersionCompatibility::Unknown);
    REQUIRE(client_version_compatibility(QStringLiteral("2.4.1"), QStringLiteral("2.x.1")) == ClientVersionCompatibility::Unknown);
    REQUIRE(client_version_compatibility(QStringLiteral("2.4.1"), QStringLiteral("2.4.1.3")) == ClientVersionCompatibility::Unknown);
}

TEST_CASE("HelloPolicy: patch and minor version differences still sync", "[qml][sync][hello-policy]") {
    for (const auto* remote : {"2.4.0", "2.4.9", "2.3.0", "2.9.0", "", "unknown"}) {
        HelloArgs args;
        args.remote_version = QString::fromLatin1(remote);
        const auto decision = decide(args);
        REQUIRE(decision.kind == HelloDecisionKind::Accept);
        REQUIRE(decision.access == HelloAccess::Sync);
    }
}

TEST_CASE("HelloPolicy: major version difference blocks sync", "[qml][sync][hello-policy]") {
    for (const auto* remote : {"3.0.0", "1.9.9"}) {
        HelloArgs args;
        args.remote_version = QString::fromLatin1(remote);
        REQUIRE(decide(args).kind == HelloDecisionKind::DisconnectClientVersionIncompatible);
    }
}

TEST_CASE("HelloPolicy: major version difference does not block pairing", "[qml][sync][hello-policy]") {
    HelloArgs args;
    args.remote_version = QStringLiteral("3.0.0");
    args.pairing_only = true;
    REQUIRE(decide(args).kind == HelloDecisionKind::Accept);
    REQUIRE(decide(args).access == HelloAccess::PairingOnly);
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

TEST_CASE("HelloPolicy: client version mismatch key normalizes empty and whitespace", "[qml][sync][hello-policy]") {
    using zinc::network::client_version_mismatch_key;
    REQUIRE(client_version_mismatch_key(QStringLiteral(" 2.6.0 "), QStringLiteral(" 2.5.2 ")) ==
            QStringLiteral("2.6.0|2.5.2"));
    REQUIRE(client_version_mismatch_key(QStringLiteral("2.6.0"), QString()) ==
            QStringLiteral("2.6.0|unknown"));
    REQUIRE(client_version_mismatch_key(QStringLiteral("   "), QStringLiteral("2.5.2")) ==
            QStringLiteral("unknown|2.5.2"));
    REQUIRE(client_version_mismatch_key(QStringLiteral("2.6.0"), QStringLiteral("2.5.2")) !=
            client_version_mismatch_key(QStringLiteral("2.5.2"), QStringLiteral("2.6.0")));
}

TEST_CASE("HelloPolicy: dismissed client version mismatches match per device and version pair", "[qml][sync][hello-policy]") {
    using zinc::network::is_client_version_mismatch_dismissed;
    using zinc::network::normalize_dismissed_client_version_mismatches;
    using zinc::network::with_client_version_mismatch_dismissed;

    const auto raw = QVariantMap{
        {QStringLiteral("  "), QStringLiteral("2.6.0|2.5.2")},
        {QStringLiteral("device-empty"), QStringLiteral("   ")},
        {QStringLiteral(" device-x "), QStringLiteral(" 2.6.0|2.4.0 ")},
    };
    const auto normalized = normalize_dismissed_client_version_mismatches(raw);
    REQUIRE(normalized.size() == 1);
    REQUIRE(normalized.value(QStringLiteral("device-x")).toString() == QStringLiteral("2.6.0|2.4.0"));

    REQUIRE_FALSE(is_client_version_mismatch_dismissed({}, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(normalized, QString(), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(normalized, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));

    const auto dismissed = with_client_version_mismatch_dismissed(
        normalized, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2"));
    REQUIRE(is_client_version_mismatch_dismissed(dismissed, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(dismissed, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.3")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(dismissed, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.7.0")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(dismissed, QStringLiteral("device-a"), QStringLiteral("2.6.1"), QStringLiteral("2.5.2")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(dismissed, QStringLiteral("device-a"), QStringLiteral("2.7.0"), QStringLiteral("2.5.2")));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(dismissed, QStringLiteral("device-b"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));

    const auto replaced = with_client_version_mismatch_dismissed(
        dismissed, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.7.0"));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(replaced, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE(is_client_version_mismatch_dismissed(replaced, QStringLiteral("device-a"), QStringLiteral("2.6.0"), QStringLiteral("2.7.0")));

    const auto unknownDismissed = with_client_version_mismatch_dismissed(
        {}, QStringLiteral("device-u"), QStringLiteral("2.6.0"), QString());
    REQUIRE(is_client_version_mismatch_dismissed(unknownDismissed, QStringLiteral("device-u"), QStringLiteral("2.6.0"), QString()));
    REQUIRE_FALSE(is_client_version_mismatch_dismissed(unknownDismissed, QStringLiteral("device-u"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
}
