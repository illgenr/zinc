#pragma once

#include "core/types.hpp"
#include <QString>
#include <QStringList>

namespace zinc::network {

// The legacy sync workspace name. Released clients before the paired-trust change only sync with
// a peer whose Hello carries their own name, so updated clients keep sending one; it never decides
// anything for an updated client. See docs/sync-workspace-removal-spec.md.
[[nodiscard]] inline QString normalize_workspace_name(const QString& workspace_name) {
    return workspace_name.simplified().toLower();
}

[[nodiscard]] inline bool is_valid_legacy_workspace_name(const QString& name) {
    return !normalize_workspace_name(name).isEmpty();
}

// "zinc-" plus the first 8 hex digits of a fresh UUID.
[[nodiscard]] inline QString generate_legacy_workspace_name() {
    const auto uuid = QString::fromStdString(Uuid::generate().to_string()).remove(QLatin1Char('-'));
    return QStringLiteral("zinc-") + uuid.left(8).toLower();
}

// First run after the paired-trust change, with no stored name: adopt the name every paired
// device was stored under when they all agree (what the old start-up fallback did), else
// generate one.
[[nodiscard]] inline QString initial_legacy_workspace_name(const QStringList& paired_device_names) {
    QString agreed;
    for (const auto& raw : paired_device_names) {
        const auto name = raw.trimmed();
        if (!is_valid_legacy_workspace_name(name)) continue;
        if (!agreed.isEmpty() && agreed != name) return generate_legacy_workspace_name();
        agreed = name;
    }
    return agreed.isEmpty() ? generate_legacy_workspace_name() : agreed;
}

enum class HelloDecisionKind {
    Accept,
    DisconnectSelf,
    DisconnectIdentityMismatch,
    DisconnectSchemaMismatch,
};

// What an accepted Hello lets the connection do. Approval of trusted inbound connections that
// were not discovered locally stays with SyncManager, which knows about discovery.
enum class HelloAccess {
    Sync,
    PairingOnly,
    NeedsApproval,
};

struct HelloDecision {
    HelloDecisionKind kind = HelloDecisionKind::Accept;
    HelloAccess access = HelloAccess::Sync;
    QString reason;
};

// Trust is per device (the paired list); workspace names play no part. A trusted peer's Hello is
// accepted whatever name it carries, and whether or not it sent `pairedTrust`.
[[nodiscard]] inline HelloDecision decide_hello(const Uuid& local_device_id,
                                                int local_db_schema_version,
                                                const Uuid& expected_peer_id,
                                                bool allow_rekey_on_hello,
                                                const Uuid& remote_device_id,
                                                int remote_db_schema_version,
                                                bool remote_is_trusted,
                                                bool pairing_only) {
    if (remote_device_id == local_device_id) {
        return {HelloDecisionKind::DisconnectSelf, HelloAccess::Sync, QStringLiteral("Hello from self")};
    }

    if (!allow_rekey_on_hello && expected_peer_id != remote_device_id) {
        return {HelloDecisionKind::DisconnectIdentityMismatch, HelloAccess::Sync,
                QStringLiteral("Peer identity mismatch")};
    }

    // Pairing exchanges metadata only, so it works across schema versions; sync does not.
    if (pairing_only) {
        return {HelloDecisionKind::Accept, HelloAccess::PairingOnly, {}};
    }

    if (local_db_schema_version > 0 &&
        remote_db_schema_version > 0 &&
        local_db_schema_version != remote_db_schema_version) {
        return {HelloDecisionKind::DisconnectSchemaMismatch, HelloAccess::Sync,
                QStringLiteral("Database schema mismatch")};
    }

    return {HelloDecisionKind::Accept,
            remote_is_trusted ? HelloAccess::Sync : HelloAccess::NeedsApproval,
            {}};
}

enum class HelloWorkspaceReason {
    // Dialing a known device ID: our Hello goes out before the peer's arrives.
    OutboundToKnownPeer,
    // The peer's Hello has arrived (inbound connections, or outbound by host).
    ReplyToHello,
    // The peer sent nothing within the wait.
    WaitTimedOut,
};

// The `ws`/`wsName` value to put in a Hello. Legacy peers disconnect unless it equals their own
// name, so a known legacy peer gets its own name echoed back. `remote_known` is true for paired
// devices, and for blocked ones (a legacy peer ignores the Unpair that follows a refused Hello).
// Never returns an empty name unless own_name is empty.
[[nodiscard]] inline QString hello_workspace_for_peer(const QString& own_name,
                                                      const QString& stored_peer_name,
                                                      const QString& remote_hello_ws,
                                                      bool remote_known,
                                                      bool remote_paired_trust,
                                                      HelloWorkspaceReason reason) {
    const auto own = own_name.trimmed();
    switch (reason) {
        case HelloWorkspaceReason::OutboundToKnownPeer: {
            const auto stored = stored_peer_name.trimmed();
            return is_valid_legacy_workspace_name(stored) ? stored : own;
        }
        case HelloWorkspaceReason::ReplyToHello: {
            const auto remote = remote_hello_ws.trimmed();
            return remote_known && !remote_paired_trust && is_valid_legacy_workspace_name(remote)
                ? remote
                : own;
        }
        case HelloWorkspaceReason::WaitTimedOut:
            return own;
    }
    return own;
}

[[nodiscard]] inline bool client_versions_match(const QString& local_client_version,
                                                const QString& remote_client_version) {
    return !local_client_version.trimmed().isEmpty() &&
           local_client_version.trimmed() == remote_client_version.trimmed();
}

} // namespace zinc::network
