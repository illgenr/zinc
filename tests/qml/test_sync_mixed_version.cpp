#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSettings>

#include <functional>
#include <map>
#include <optional>

#include "legacy_sync_peer.hpp"
#include "network/sync_manager.hpp"
#include "ui/DataStore.hpp"
#include "ui/controllers/SyncController.hpp"

// The mixed-version matrix from docs/sync-workspace-removal-spec.md: updated clients sync with
// paired devices whatever their legacy workspace names, and keep released (legacy) clients,
// which still compare names, syncing without re-pairing.

namespace {

using zinc::Uuid;
using zinc::network::SyncManager;
using zinc::test::LegacySyncPeer;

class EnvVarGuard {
public:
    explicit EnvVarGuard(const char* name)
        : name_(name), old_(qgetenv(name)), had_(qEnvironmentVariableIsSet(name)) {}
    ~EnvVarGuard() {
        if (had_) qputenv(name_.constData(), old_);
        else qunsetenv(name_.constData());
    }

private:
    QByteArray name_;
    QByteArray old_;
    bool had_ = false;
};

bool spinUntil(const std::function<bool()>& predicate, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return true;
}

const int kSchema = zinc::ui::DataStore::kCurrentSchemaVersion;

// An updated client: a SyncManager that approves inbound connections from trusted devices (the
// approval prompt for undiscovered inbound connections is unrelated to workspace names).
struct Updated {
    Uuid id = Uuid::generate();
    SyncManager manager;
    std::set<Uuid> connected;
    std::set<Uuid> approvalPrompts;
    std::map<Uuid, QString> observed;

    Updated(const QString& legacyName, const QString& deviceName) {
        manager.initialize(zinc::crypto::generate_keypair(), legacyName, deviceName, id);
        manager.setCompatibilityInfo(QString{}, kSchema);
        QObject::connect(&manager, &SyncManager::peerConnected, &manager,
                         [this](const Uuid& peer) { connected.insert(peer); });
        QObject::connect(&manager, &SyncManager::peerDisconnected, &manager,
                         [this](const Uuid& peer) { connected.erase(peer); });
        QObject::connect(&manager, &SyncManager::peerApprovalRequired, &manager,
                         [this](const Uuid& peer, const QString&, const QString&, uint16_t, const QString&) {
                             approvalPrompts.insert(peer);
                         });
        QObject::connect(&manager, &SyncManager::peerLegacyNameObserved, &manager,
                         [this](const Uuid& peer, const QString& name) { observed[peer] = name; });
    }

    void trust(const Uuid& peer) { manager.setTrustedPeerIds({peer}); }
    void approveTrustedPrompts() {
        QObject::connect(&manager, &SyncManager::peerApprovalRequired, &manager,
                         [this](const Uuid& peer, const QString&, const QString&, uint16_t, const QString&) {
                             manager.approvePeer(peer, true);
                         });
    }
};

#define REQUIRE_LISTENING(...)                                              \
    do {                                                                    \
        if (!(__VA_ARGS__)) SKIP("TCP listen not permitted in this environment"); \
    } while (false)

} // namespace

TEST_CASE("Mixed versions: two updated clients with different legacy names sync", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    Updated b(QStringLiteral("zinc-bbbb2222"), QStringLiteral("Phone"));
    a.trust(b.id);
    b.trust(a.id);
    b.approveTrustedPrompts();
    REQUIRE_LISTENING(a.manager.start(0) && b.manager.start(0) && b.manager.listeningPort() != 0);

    a.manager.connectToEndpoint(b.id, QStringLiteral("127.0.0.1"), b.manager.listeningPort());
    REQUIRE(spinUntil([&] { return a.connected.count(b.id) && b.connected.count(a.id); }, 5000));
    // Each learns the other's legacy name for later Hellos.
    REQUIRE(spinUntil([&] { return a.observed[b.id] == QStringLiteral("zinc-bbbb2222"); }, 2000));
    REQUIRE(a.manager.legacyWorkspaceName() == QStringLiteral("zinc-aaaa1111"));
}

TEST_CASE("Mixed versions: an updated client dialing a legacy peer echoes its name", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    legacy.trusted.insert(a.id);
    a.trust(legacy.id);
    a.manager.setPeerLegacyNames({{legacy.id, QStringLiteral("Phone Notes")}});
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    a.manager.connectToEndpoint(legacy.id, QStringLiteral("127.0.0.1"), legacy.port());
    REQUIRE(spinUntil([&] { return a.connected.count(legacy.id) && legacy.isSyncingWith(a.id); }, 5000));
    REQUIRE(legacy.mismatch_disconnects == 0);
    REQUIRE(legacy.hello_ws_received == QStringList{QStringLiteral("Phone Notes")});
}

TEST_CASE("Mixed versions: an updated client learns a legacy peer's name from a refused dial", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    legacy.trusted.insert(a.id);
    a.trust(legacy.id);
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    // Nothing stored: the first Hello carries A's own name and the legacy peer refuses it, but its
    // own Hello tells A the name to use next time.
    a.manager.connectToEndpoint(legacy.id, QStringLiteral("127.0.0.1"), legacy.port());
    REQUIRE(spinUntil([&] { return legacy.mismatch_disconnects == 1; }, 5000));
    REQUIRE(spinUntil([&] { return a.manager.peerLegacyName(legacy.id) == QStringLiteral("Phone Notes"); }, 5000));
    REQUIRE(spinUntil([&] { return !a.manager.isPeerConnected(legacy.id); }, 5000));

    a.manager.connectToEndpoint(legacy.id, QStringLiteral("127.0.0.1"), legacy.port());
    REQUIRE(spinUntil([&] { return a.connected.count(legacy.id) && legacy.isSyncingWith(a.id); }, 5000));
}

TEST_CASE("Mixed versions: a legacy peer dialing an updated client gets its name echoed", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    a.approveTrustedPrompts();
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    legacy.trusted.insert(a.id);
    a.trust(legacy.id);
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    legacy.dial(a.manager.listeningPort());
    REQUIRE(spinUntil([&] { return a.connected.count(legacy.id) && legacy.isSyncingWith(a.id); }, 5000));
    REQUIRE(legacy.mismatch_disconnects == 0);
    REQUIRE(legacy.hello_ws_received == QStringList{QStringLiteral("Phone Notes")});
    REQUIRE(a.observed[legacy.id] == QStringLiteral("Phone Notes"));
}

TEST_CASE("Mixed versions: an inbound connection sends its own name when the peer stays silent", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    Updated b(QStringLiteral("zinc-bbbb2222"), QStringLiteral("Phone"));
    a.manager.setHelloWaitMs(200);
    b.manager.setHelloWaitMs(200);
    a.trust(b.id);
    b.trust(a.id);
    b.approveTrustedPrompts();
    REQUIRE_LISTENING(a.manager.start(0) && b.manager.start(0) && b.manager.listeningPort() != 0);

    // Dialing by host with a placeholder ID: neither side knows the other, so both wait, time
    // out and send their own names, which updated clients accept.
    a.manager.connectToEndpoint(Uuid::generate(), QStringLiteral("127.0.0.1"), b.manager.listeningPort(), true);
    REQUIRE(spinUntil([&] { return a.connected.count(b.id) && b.connected.count(a.id); }, 5000));
}

TEST_CASE("Mixed versions: pairing with a legacy peer keeps its name", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    // The legacy peer is also paired with another device under its current name.
    const auto otherPeer = Uuid::generate();
    legacy.trusted.insert(otherPeer);
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    std::optional<bool> accepted;
    QObject::connect(&a.manager, &SyncManager::pairingResponseReceived, &a.manager,
                     [&](const Uuid&, bool ok, const QString&) { accepted = ok; });
    QObject::connect(&a.manager, &SyncManager::peerHelloReceived, &a.manager,
                     [&](const Uuid& peer, const QString&, const QString&, uint16_t) {
                         if (peer == legacy.id) a.manager.sendPairingRequest(peer);
                     });
    a.manager.connectToEndpoint(legacy.id, QStringLiteral("127.0.0.1"), legacy.port(), false, true);

    REQUIRE(spinUntil([&] { return legacy.pending_request.has_value(); }, 5000));
    // The request proposes the target's own name and never asks it to join another workspace.
    REQUIRE(legacy.pending_request->value("workspaceProposal").toString() == QStringLiteral("Phone Notes"));
    REQUIRE(legacy.pending_request->value("workspaceId").toString() == QStringLiteral("Phone Notes"));
    REQUIRE_FALSE(legacy.pending_request->contains(QStringLiteral("joinWorkspace")));

    REQUIRE(legacy.acceptPendingRequest());
    REQUIRE(spinUntil([&] { return accepted.has_value(); }, 5000));
    REQUIRE(*accepted);
    REQUIRE(legacy.name_changes == 0);
    REQUIRE(legacy.workspace_name == QStringLiteral("Phone Notes"));
    REQUIRE(legacy.trusted.count(otherPeer) == 1);
    REQUIRE(a.manager.legacyWorkspaceName() == QStringLiteral("zinc-aaaa1111"));
    REQUIRE(spinUntil([&] { return a.observed[legacy.id] == QStringLiteral("Phone Notes"); }, 2000));
}

TEST_CASE("Mixed versions: a legacy peer that already trusts the requester accepts without a prompt", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    legacy.trusted.insert(a.id);
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    std::optional<bool> accepted;
    QObject::connect(&a.manager, &SyncManager::pairingResponseReceived, &a.manager,
                     [&](const Uuid&, bool ok, const QString&) { accepted = ok; });
    QObject::connect(&a.manager, &SyncManager::peerHelloReceived, &a.manager,
                     [&](const Uuid& peer, const QString&, const QString&, uint16_t) {
                         if (peer == legacy.id) a.manager.sendPairingRequest(peer);
                     });
    a.manager.connectToEndpoint(legacy.id, QStringLiteral("127.0.0.1"), legacy.port(), false, true);

    REQUIRE(spinUntil([&] { return accepted.has_value(); }, 5000));
    REQUIRE(*accepted);
    REQUIRE(legacy.auto_accepted_requests == 1);
    REQUIRE_FALSE(legacy.pending_request.has_value());
}

TEST_CASE("Mixed versions: a legacy peer pairing with an updated client keeps both names and syncs", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    a.approveTrustedPrompts();
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    std::optional<Uuid> requester;
    QObject::connect(&a.manager, &SyncManager::pairingRequestReceived, &a.manager,
                     [&](const Uuid& peer, const QString&, const QString&, uint16_t, const QString&) {
                         requester = peer;
                     });
    legacy.dial(a.manager.listeningPort(), true);
    REQUIRE(spinUntil([&] { return a.manager.isPeerReadyForPairing(legacy.id); }, 5000));
    REQUIRE(legacy.sendPairingRequest(a.id));
    REQUIRE(spinUntil([&] { return requester.has_value(); }, 5000));
    REQUIRE(*requester == legacy.id);

    // Accepting saves the pairing and changes nothing else: the response names the requester's
    // own workspace, so it keeps its name too.
    a.manager.sendPairingResponse(legacy.id, true, QString{});
    REQUIRE(spinUntil([&] { return legacy.pairing_response.has_value(); }, 5000));
    REQUIRE(legacy.pairing_response->value("workspaceDecisionLocked").toBool());
    REQUIRE(legacy.pairing_response->value("workspaceProposal").toString() == QStringLiteral("Phone Notes"));
    REQUIRE(legacy.pairing_response->value("workspaceId").toString() == QStringLiteral("Phone Notes"));
    REQUIRE(legacy.name_changes == 0);
    REQUIRE(a.manager.legacyWorkspaceName() == QStringLiteral("zinc-aaaa1111"));
    REQUIRE(spinUntil([&] { return a.observed[legacy.id] == QStringLiteral("Phone Notes"); }, 2000));

    // Now paired on both sides; the legacy peer's sync connection is accepted.
    a.trust(legacy.id);
    legacy.dial(a.manager.listeningPort());
    REQUIRE(spinUntil([&] { return a.connected.count(legacy.id) && legacy.isSyncingWith(a.id); }, 5000));
    REQUIRE(legacy.mismatch_disconnects == 0);
}

TEST_CASE("Mixed versions: a legacy peer without a name joins the updated client's name", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    a.approveTrustedPrompts();
    LegacySyncPeer legacy(QString{}, QStringLiteral("Phone"), kSchema);
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    std::optional<Uuid> requester;
    QObject::connect(&a.manager, &SyncManager::pairingRequestReceived, &a.manager,
                     [&](const Uuid& peer, const QString&, const QString&, uint16_t, const QString&) {
                         requester = peer;
                     });
    legacy.dial(a.manager.listeningPort(), true);
    REQUIRE(spinUntil([&] { return a.manager.isPeerReadyForPairing(legacy.id); }, 5000));
    REQUIRE(legacy.sendPairingRequest(a.id));
    REQUIRE(spinUntil([&] { return requester.has_value(); }, 5000));

    a.manager.sendPairingResponse(legacy.id, true, QString{});
    REQUIRE(spinUntil([&] { return legacy.pairing_response.has_value(); }, 5000));
    REQUIRE(legacy.pairing_response->value("workspaceProposal").toString() == QStringLiteral("zinc-aaaa1111"));
    REQUIRE(legacy.workspace_name == QStringLiteral("zinc-aaaa1111"));
    REQUIRE(a.manager.legacyWorkspaceName() == QStringLiteral("zinc-aaaa1111"));
    REQUIRE(spinUntil([&] { return a.observed[legacy.id] == QStringLiteral("zinc-aaaa1111"); }, 2000));

    a.trust(legacy.id);
    legacy.dial(a.manager.listeningPort());
    REQUIRE(spinUntil([&] { return a.connected.count(legacy.id) && legacy.isSyncingWith(a.id); }, 5000));
}

TEST_CASE("Mixed versions: an unpaired device gets the approval prompt and no workspace prompt", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    for (const auto& legacyName : {QStringLiteral("zinc-aaaa1111"), QStringLiteral("Other Notes")}) {
        Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
        LegacySyncPeer legacy(legacyName, QStringLiteral("Phone"), kSchema);
        legacy.trusted.insert(a.id);
        REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

        legacy.dial(a.manager.listeningPort());
        REQUIRE(spinUntil([&] { return a.approvalPrompts.count(legacy.id) == 1; }, 5000));
        REQUIRE(a.connected.empty());
    }
}

TEST_CASE("Mixed versions: a blocked device is still refused with Unpair", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    Updated a(QStringLiteral("zinc-aaaa1111"), QStringLiteral("Laptop"));
    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    legacy.trusted.insert(a.id);
    a.manager.setBlockedPeerIds({legacy.id});
    REQUIRE_LISTENING(a.manager.start(0) && legacy.start());

    legacy.dial(a.manager.listeningPort());
    // The legacy peer only honours Unpair after a Hello, so the Hello must arrive first.
    REQUIRE(spinUntil([&] { return legacy.unpair_received; }, 5000));
    REQUIRE(a.connected.empty());
    REQUIRE(a.approvalPrompts.empty());
}

TEST_CASE("Mixed versions: an updated Hello carries pairedTrust and a non-empty name", "[qml][sync][mixed-version]") {
    EnvVarGuard guard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    // An empty configured name is replaced, so legacy peers never see an empty `ws`.
    SyncManager manager;
    manager.initialize(zinc::crypto::generate_keypair(), QString{}, QStringLiteral("Laptop"), Uuid::generate());
    REQUIRE(manager.legacyWorkspaceName().startsWith(QStringLiteral("zinc-")));

    LegacySyncPeer legacy(QStringLiteral("Phone Notes"), QStringLiteral("Phone"), kSchema);
    REQUIRE_LISTENING(manager.start(0) && legacy.start());
    legacy.dial(manager.listeningPort());
    REQUIRE(spinUntil([&] { return !legacy.hello_ws_received.isEmpty() || legacy.mismatch_disconnects > 0; }, 5000));
    // Untrusted: the reply carries this device's own name.
    REQUIRE(legacy.hello_ws_received.value(0) == manager.legacyWorkspaceName());
}
