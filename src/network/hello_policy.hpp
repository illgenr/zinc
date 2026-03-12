#pragma once

#include "core/types.hpp"
#include <QString>

namespace zinc::network {

[[nodiscard]] inline QString normalize_workspace_name(const QString& workspace_name) {
    return workspace_name.simplified().toLower();
}

enum class HelloDecisionKind {
    Accept,
    AcceptPairingBootstrap,
    DisconnectSelf,
    DisconnectIdentityMismatch,
    DisconnectWorkspaceMismatch,
};

struct HelloDecision {
    HelloDecisionKind kind = HelloDecisionKind::Accept;
    QString reason;
};

[[nodiscard]] inline HelloDecision decide_hello(const Uuid& local_device_id,
                                                const QString& local_workspace_name,
                                                const Uuid& expected_peer_id,
                                                bool allow_rekey_on_hello,
                                                const Uuid& remote_device_id,
                                                const QString& remote_workspace_name) {
    if (remote_device_id == local_device_id) {
        return {HelloDecisionKind::DisconnectSelf, QStringLiteral("Hello from self")};
    }

    if (!allow_rekey_on_hello && expected_peer_id != remote_device_id) {
        return {HelloDecisionKind::DisconnectIdentityMismatch, QStringLiteral("Peer identity mismatch")};
    }

    const auto local_workspace_key = normalize_workspace_name(local_workspace_name);
    const auto remote_workspace_key = normalize_workspace_name(remote_workspace_name);
    if (remote_workspace_key != local_workspace_key) {
        const bool pairing_bootstrap =
            allow_rekey_on_hello && (remote_workspace_key.isEmpty() || local_workspace_key.isEmpty());
        if (pairing_bootstrap) {
            return {HelloDecisionKind::AcceptPairingBootstrap, QStringLiteral("Pairing bootstrap allowed")};
        }
        return {HelloDecisionKind::DisconnectWorkspaceMismatch, QStringLiteral("Workspace mismatch")};
    }

    return {HelloDecisionKind::Accept, QString{}};
}

} // namespace zinc::network
