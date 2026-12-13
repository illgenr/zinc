#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>

#include <functional>

#include "core/types.hpp"
#include "crypto/keys.hpp"
#include "network/sync_manager.hpp"
#include "ui/DataStore.hpp"
#include "ui/controllers/SyncController.hpp"

namespace {

class EnvVarGuard {
public:
    explicit EnvVarGuard(const char* name)
        : name_(name)
        , old_(qgetenv(name))
        , had_(qEnvironmentVariableIsSet(name))
    {
    }

    ~EnvVarGuard() {
        if (had_) {
            qputenv(name_.constData(), old_);
        } else {
            qunsetenv(name_.constData());
        }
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
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return true;
}

} // namespace

TEST_CASE("SyncManager: incoming manual connection requires approval", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    auto keysA = zinc::crypto::generate_keypair();
    auto keysB = zinc::crypto::generate_keypair();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;

    a.initialize(keysA, workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(keysB, workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool approvalRequested = false;
    bool peerConnectedBeforeApproval = false;
    zinc::Uuid requestedPeer{};
    QString requestedName;
    QString requestedHost;
    uint16_t requestedPort = 0;

    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& deviceId,
                             const QString& deviceName,
                             const QString& host,
                             uint16_t port) {
                         approvalRequested = true;
                         requestedPeer = deviceId;
                         requestedName = deviceName;
                         requestedHost = host;
                         requestedPort = port;
                     });

    bool connectedAfterApproval = false;
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& deviceId) {
                         if (!approvalRequested) {
                             peerConnectedBeforeApproval = true;
                         }
                         if (deviceId == requestedPeer) {
                             connectedAfterApproval = true;
                         }
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return approvalRequested; }, 5000));
    REQUIRE(!requestedPeer.is_nil());
    REQUIRE(requestedName.isEmpty() == false);
    REQUIRE(requestedHost.isEmpty() == false);
    REQUIRE(requestedPort != 0);
    REQUIRE_FALSE(peerConnectedBeforeApproval);
    REQUIRE(b.connectedPeerCount() == 0);

    b.approvePeer(requestedPeer, true);
    REQUIRE(spinUntil([&]() { return connectedAfterApproval; }, 5000));
    REQUIRE(b.connectedPeerCount() == 1);

    QSignalSpy snapshotSpy(&b, &zinc::network::SyncManager::pageSnapshotReceived);
    const auto snapshot = QJsonDocument(QJsonObject{
        {QStringLiteral("pages"), QJsonArray{}},
    }).toJson(QJsonDocument::Compact);
    a.sendPageSnapshot(std::vector<uint8_t>(snapshot.begin(), snapshot.end()));
    REQUIRE(spinUntil([&snapshotSpy]() { return snapshotSpy.count() == 1; }, 5000));
    REQUIRE(snapshotSpy.at(0).at(1).toJsonObject().isEmpty());
}

TEST_CASE("SyncManager: snapshots from a peer awaiting approval wait for the approval", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA,
                 QStringLiteral("User A"));
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({});

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool approvalRequested = false;
    QString approvalUserName;
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& deviceId, const QString&, const QString&, uint16_t,
                             const QString& userName) {
                         if (deviceId != deviceA) return;
                         approvalRequested = true;
                         approvalUserName = userName;
                     });
    bool aConnected = false;
    QObject::connect(&a, &zinc::network::SyncManager::peerConnected,
                     &a, [&](const zinc::Uuid& deviceId) { aConnected = aConnected || deviceId == deviceB; });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());
    REQUIRE(spinUntil([&]() { return approvalRequested && aConnected; }, 5000));
    REQUIRE(approvalUserName == QStringLiteral("User A"));

    QSignalSpy snapshotSpy(&b, &zinc::network::SyncManager::pageSnapshotReceived);
    const auto send = [&a](const QJsonObject& obj) {
        const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        a.sendPageSnapshot(std::vector<uint8_t>(bytes.begin(), bytes.end()));
    };
    send(QJsonObject{{QStringLiteral("manifestOnly"), true},
                     {QStringLiteral("pageManifest"), QJsonArray{}}});
    send(QJsonObject{{QStringLiteral("pages"), QJsonArray{QJsonObject{{QStringLiteral("pageId"), QStringLiteral("p1")}}}}});

    // Nothing from an unapproved peer reaches the sync pipeline.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    REQUIRE(snapshotSpy.isEmpty());

    // Once approved, the peer's manifest is replayed so this side answers it with what the peer lacks.
    b.approvePeer(deviceA, true);
    REQUIRE(spinUntil([&]() { return !snapshotSpy.isEmpty(); }, 5000));
    timer.restart();
    while (timer.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    REQUIRE(snapshotSpy.count() == 1);
    REQUIRE(snapshotSpy.at(0).at(1).toJsonObject().value(QStringLiteral("manifestOnly")).toBool());
}

TEST_CASE("SyncManager: database schema mismatch blocks handshake", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.setCompatibilityInfo(QStringLiteral("1.1.0"), 16);
    b.setCompatibilityInfo(QStringLiteral("1.1.0"), 17);

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool schemaMismatch = false;
    bool peerConnected = false;
    int remoteSchema = 0;
    int localSchema = 0;
    QObject::connect(&b, &zinc::network::SyncManager::peerSchemaMismatch,
                     &b, [&](const zinc::Uuid& deviceId,
                             int remoteDbSchemaVersion,
                             int localDbSchemaVersion,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         schemaMismatch = deviceId == deviceA;
                         remoteSchema = remoteDbSchemaVersion;
                         localSchema = localDbSchemaVersion;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid&) {
                         peerConnected = true;
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return schemaMismatch; }, 5000));
    REQUIRE(remoteSchema == 16);
    REQUIRE(localSchema == 17);
    REQUIRE_FALSE(peerConnected);
    REQUIRE(b.connectedPeerCount() == 0);
}

TEST_CASE("SyncManager: Zinc major version difference blocks handshake", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.setCompatibilityInfo(QStringLiteral("3.0.0"), 16);
    b.setCompatibilityInfo(QStringLiteral("2.4.1"), 16);
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool incompatible = false;
    bool peerConnected = false;
    QString remoteVersion;
    QString localVersion;
    QObject::connect(&b, &zinc::network::SyncManager::peerClientVersionIncompatible,
                     &b, [&](const zinc::Uuid& deviceId,
                             const QString& remoteClientVersion,
                             const QString& localClientVersion,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         incompatible = deviceId == deviceA;
                         remoteVersion = remoteClientVersion;
                         localVersion = localClientVersion;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid&) { peerConnected = true; });
    QSignalSpy mismatchWarnings(&b, &zinc::network::SyncManager::peerClientVersionMismatch);

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return incompatible; }, 5000));
    REQUIRE(remoteVersion == QStringLiteral("3.0.0"));
    REQUIRE(localVersion == QStringLiteral("2.4.1"));
    REQUIRE_FALSE(peerConnected);
    REQUIRE(b.connectedPeerCount() == 0);
    REQUIRE(mismatchWarnings.isEmpty());
}

namespace {

// Connects two trusted managers with the given versions; returns how many version warnings B
// raised once the peer connected.
int versionWarningsAfterConnect(const QString& versionA, const QString& versionB) {
    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.setCompatibilityInfo(versionA, 16);
    b.setCompatibilityInfo(versionB, 16);
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) return -1;

    bool connected = false;
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& deviceId) { connected = deviceId == deviceA; });
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& deviceId, const QString&, const QString&, uint16_t) {
                         b.approvePeer(deviceId, true);
                     });
    QSignalSpy mismatchWarnings(&b, &zinc::network::SyncManager::peerClientVersionMismatch);
    QSignalSpy incompatible(&b, &zinc::network::SyncManager::peerClientVersionIncompatible);

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());
    if (!spinUntil([&]() { return connected; }, 5000)) return -2;
    // Warnings are queued; let them arrive.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    return incompatible.isEmpty() ? static_cast<int>(mismatchWarnings.count()) : -3;
}

} // namespace

TEST_CASE("SyncManager: Zinc patch version difference syncs without a warning", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const auto warnings = versionWarningsAfterConnect(QStringLiteral("2.4.3"), QStringLiteral("2.4.1"));
    if (warnings == -1) SKIP("TCP listen/connect not permitted in this environment");
    REQUIRE(warnings == 0);
}

TEST_CASE("SyncManager: Zinc minor version difference syncs with a warning", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const auto warnings = versionWarningsAfterConnect(QStringLiteral("2.5.0"), QStringLiteral("2.4.1"));
    if (warnings == -1) SKIP("TCP listen/connect not permitted in this environment");
    REQUIRE(warnings == 1);
}

TEST_CASE("SyncManager: missing remote schema metadata warns without blocking", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    // Same Zinc version on both sides, so only the missing schema metadata warns.
    a.setCompatibilityInfo(QString{}, -1);
    b.setCompatibilityInfo(QString{}, 16);
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool warningEmitted = false;
    bool connected = false;
    QObject::connect(&b, &zinc::network::SyncManager::peerClientVersionMismatch,
                     &b, [&](const zinc::Uuid& deviceId,
                             const QString&,
                             const QString&,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         warningEmitted = deviceId == deviceA;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& deviceId) {
                         connected = deviceId == deviceA;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& deviceId,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         b.approvePeer(deviceId, true);
                     });

    QSignalSpy errors(&b, &zinc::network::SyncManager::error);
    QSignalSpy warnings(&b, &zinc::network::SyncManager::warning);

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return warningEmitted && connected && !warnings.isEmpty(); }, 5000));
    REQUIRE(b.connectedPeerCount() == 1);
    // Sync continues, so the mismatch is a warning; error listeners treat errors as failures.
    REQUIRE(warnings.first().first().toString().contains(QStringLiteral("Device A")));
    REQUIRE(errors.isEmpty());
}

TEST_CASE("SyncManager: pairing-only bootstrap does not auto-connect until approved", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    auto keysA = zinc::crypto::generate_keypair();
    auto keysB = zinc::crypto::generate_keypair();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;

    a.initialize(keysA, workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(keysB, workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool helloSeen = false;
    bool connectedBeforeApproval = false;
    bool connectedAfterApproval = false;

    QObject::connect(&a, &zinc::network::SyncManager::peerHelloReceived,
                     &a, [&](const zinc::Uuid& peerId,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         if (peerId == deviceB) {
                             helloSeen = true;
                         }
                     });

    QObject::connect(&a, &zinc::network::SyncManager::peerConnected,
                     &a, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceB) {
                             if (!helloSeen) {
                                 return;
                             }
                             connectedAfterApproval = true;
                         }
                     });

    a.connectToEndpoint(zinc::Uuid::generate(),
                        QStringLiteral("localhost"),
                        b.listeningPort(),
                        true,
                        true);

    REQUIRE(spinUntil([&]() { return helloSeen; }, 5000));
    connectedBeforeApproval = a.connectedPeerCount() > 0;
    REQUIRE_FALSE(connectedBeforeApproval);

    a.approvePeer(deviceB, true);
    REQUIRE(spinUntil([&]() { return connectedAfterApproval; }, 5000));
    REQUIRE(a.connectedPeerCount() == 1);
}

TEST_CASE("SyncManager: approving during approval callback emits peerConnected asynchronously", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    auto keysA = zinc::crypto::generate_keypair();
    auto keysB = zinc::crypto::generate_keypair();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;

    a.initialize(keysA, workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(keysB, workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool inApprovalHandler = false;
    bool peerConnectedDuringApproval = false;
    bool connectedAfterApproval = false;
    zinc::Uuid requestedPeer{};

    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& deviceId,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         inApprovalHandler = true;
                         requestedPeer = deviceId;
                         b.approvePeer(deviceId, true);
                         inApprovalHandler = false;
                     });

    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& deviceId) {
                         if (deviceId != requestedPeer) {
                             return;
                         }
                         if (inApprovalHandler) {
                             peerConnectedDuringApproval = true;
                         }
                         connectedAfterApproval = true;
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return connectedAfterApproval; }, 5000));
    REQUIRE_FALSE(peerConnectedDuringApproval);
    REQUIRE(b.connectedPeerCount() == 1);
}

TEST_CASE("SyncManager: stop defers live connection teardown during active snapshot traffic", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    auto keysA = zinc::crypto::generate_keypair();
    auto keysB = zinc::crypto::generate_keypair();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    a.initialize(keysA, workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(keysB, workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool connectedA = false;
    bool connectedB = false;

    QObject::connect(&a, &zinc::network::SyncManager::peerConnected,
                     &a, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceB) {
                             connectedA = true;
                         }
                     });

    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& peerId,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         b.approvePeer(peerId, true);
                     });

    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceA) {
                             connectedB = true;
                         }
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return connectedA && connectedB; }, 5000));
    REQUIRE(a.connectedPeerCount() == 1);
    REQUIRE(b.connectedPeerCount() == 1);

    const std::vector<uint8_t> payload(2 * 1024 * 1024, static_cast<uint8_t>('x'));
    a.sendPageSnapshot(payload);

    b.stop();

    REQUIRE_FALSE(b.isSyncing());
    REQUIRE(b.connectedPeerCount() == 0);

    QElapsedTimer drainTimer;
    drainTimer.start();
    while (drainTimer.elapsed() < 200) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
}

TEST_CASE("SyncManager: device pairing between different legacy names requires remote confirmation", "[qml][sync]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    auto keysA = zinc::crypto::generate_keypair();
    auto keysB = zinc::crypto::generate_keypair();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;

    a.initialize(keysA, workspaceName, QStringLiteral("Device A"), deviceA, QStringLiteral("User A"));
    b.initialize(keysB, QStringLiteral("Other Workspace"), QStringLiteral("Device B"), deviceB);
    a.setTrustedPeerIds({});
    b.setTrustedPeerIds({});

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool helloSeen = false;
    bool pairingRequestReceived = false;
    bool pairingResponseReceived = false;
    QString requestedDeviceName;
    QString requestedUserName;

    QObject::connect(&a, &zinc::network::SyncManager::peerHelloReceived,
                     &a, [&](const zinc::Uuid& peerId,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         if (peerId == deviceB) {
                             helloSeen = true;
                         }
                     });

    QObject::connect(&b, &zinc::network::SyncManager::pairingRequestReceived,
                     &b, [&](const zinc::Uuid& peerId,
                             const QString& deviceName,
                             const QString&,
                             uint16_t,
                             const QString& userName) {
                         if (peerId == deviceA) {
                             pairingRequestReceived = true;
                             requestedDeviceName = deviceName;
                             requestedUserName = userName;
                         }
                     });

    QObject::connect(&a, &zinc::network::SyncManager::pairingResponseReceived,
                     &a, [&](const zinc::Uuid& peerId,
                             bool,
                             const QString&) {
                         if (peerId == deviceB) {
                             pairingResponseReceived = true;
                         }
                     });

    a.connectToEndpoint(zinc::Uuid::generate(),
                        QStringLiteral("localhost"),
                        b.listeningPort(),
                        true,
                        true);

    REQUIRE(spinUntil([&]() { return helloSeen; }, 5000));

    a.sendPairingRequest(deviceB);
    REQUIRE(spinUntil([&]() { return pairingRequestReceived; }, 5000));
    REQUIRE(requestedDeviceName == QStringLiteral("Device A"));
    REQUIRE(requestedUserName == QStringLiteral("User A"));

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 300) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    REQUIRE_FALSE(pairingResponseReceived);

    b.sendPairingResponse(deviceA, true, {});
    REQUIRE(spinUntil([&]() { return pairingResponseReceived; }, 5000));
    // Pairing never moves either device to another legacy workspace name.
    REQUIRE(a.legacyWorkspaceName() == workspaceName);
    REQUIRE(b.legacyWorkspaceName() == QStringLiteral("Other Workspace"));
}

TEST_CASE("SyncManager: direct share request crosses workspaces without workspace pairing", "[qml][sync][share]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();
    const auto channelId = QString::fromStdString(zinc::Uuid::generate().to_string());

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Alice Workspace"),
                 QStringLiteral("Alice Laptop"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Bob Workspace"),
                 QStringLiteral("Bob Phone"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool helloSeen = false;
    bool workspacePairingRequested = false;
    bool shareRequested = false;
    bool shareAccepted = false;
    int workspaceSnapshotsReceived = 0;
    int directPayloadsReceived = 0;
    QString requesterUserName;
    QString responderUserName;
    QString receivedChannelId;
    QString receivedPayloadChannelId;

    QObject::connect(&a, &zinc::network::SyncManager::peerHelloReceived,
                     &a, [&](const zinc::Uuid& peerId,
                             const QString&,
                             const QString&,
                             uint16_t) {
                         if (peerId == deviceB) helloSeen = true;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::pairingRequestReceived,
                     &b, [&](const zinc::Uuid&, const QString&, const QString&, uint16_t, const QString&) {
                         workspacePairingRequested = true;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::directShareRequestReceived,
                     &b, [&](const zinc::Uuid& peerId,
                             const QString&,
                             const QString& userName,
                             const QString&,
                             uint16_t,
                             const QString& shareChannelId) {
                         if (peerId != deviceA) return;
                         shareRequested = true;
                         requesterUserName = userName;
                         receivedChannelId = shareChannelId;
                         b.sendDirectShareResponse(peerId, shareChannelId,
                                                   QStringLiteral("Bob"), true, false, {});
                     });
    QObject::connect(&a, &zinc::network::SyncManager::directShareResponseReceived,
                     &a, [&](const zinc::Uuid& peerId,
                             const QString&,
                             const QString& userName,
                             bool accepted,
                             bool blocked,
                             const QString&,
                             const QString& shareChannelId,
                             const QString&,
                             uint16_t) {
                         if (peerId != deviceB) return;
                         shareAccepted = accepted && !blocked && shareChannelId == channelId;
                         responderUserName = userName;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::pageSnapshotReceived,
                     &b, [&](const QByteArray&, const QJsonObject&, const zinc::Uuid&, const QString&) {
                         ++workspaceSnapshotsReceived;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::directSharePayloadReceived,
                     &b, [&](const zinc::Uuid& peerId,
                             const QString& shareChannelId,
                             const QByteArray&) {
                         if (peerId != deviceA) return;
                         ++directPayloadsReceived;
                         receivedPayloadChannelId = shareChannelId;
                     });

    a.connectToEndpoint(zinc::Uuid::generate(),
                        QStringLiteral("localhost"),
                        b.listeningPort(),
                        true,
                        true);
    REQUIRE(spinUntil([&]() { return helloSeen; }, 5000));
    REQUIRE(a.sendDirectShareRequest(deviceB, channelId, QStringLiteral("Alice")));
    REQUIRE(spinUntil([&]() { return shareRequested && shareAccepted; }, 5000));

    REQUIRE_FALSE(workspacePairingRequested);
    REQUIRE(requesterUserName == QStringLiteral("Alice"));
    REQUIRE(responderUserName == QStringLiteral("Bob"));
    REQUIRE(receivedChannelId == channelId);

    const QByteArray workspacePayload(
        R"({"kind":"workspaceSnapshot","pages":[{"id":"private"}]})");
    a.sendPageSnapshot(std::vector<uint8_t>(workspacePayload.begin(), workspacePayload.end()));
    QElapsedTimer quietPeriod;
    quietPeriod.start();
    while (quietPeriod.elapsed() < 100) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    REQUIRE(workspaceSnapshotsReceived == 0);

    const QByteArray sharedPayload(
        R"({"kind":"directSharePages","sharedPages":[{"id":"shared"}]})");
    REQUIRE(a.sendDirectSharePayload(
        deviceB, channelId,
        std::vector<uint8_t>(sharedPayload.begin(), sharedPayload.end())));
    REQUIRE(spinUntil([&]() { return directPayloadsReceived == 1; }, 5000));
    REQUIRE(receivedPayloadChannelId == channelId);
}

TEST_CASE("SyncController: direct share response reconnects after the request connection closes",
          "[qml][sync][share]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto requesterId = zinc::Uuid::generate();
    const auto channelId = QString::fromStdString(zinc::Uuid::generate().to_string());

    zinc::network::SyncManager requester;
    requester.initialize(
        zinc::crypto::generate_keypair(),
        QStringLiteral("Alice Workspace"),
        QStringLiteral("Alice Laptop"),
        requesterId,
        QStringLiteral("Alice"));

    zinc::ui::SyncController responder;
    REQUIRE(responder.configureTransientEphemeral(
        QStringLiteral("Bob Workspace"), QStringLiteral("Bob Phone")));

    if (!requester.start(0) || !responder.startSync() ||
        requester.listeningPort() == 0 || responder.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    zinc::Uuid responderId;
    QObject::connect(
        &requester, &zinc::network::SyncManager::peerHelloReceived,
        &requester,
        [&](const zinc::Uuid& peerId, const QString&, const QString&, uint16_t) {
            responderId = peerId;
        });

    QString receivedDeviceId;
    QString receivedChannelId;
    QObject::connect(
        &responder, &zinc::ui::SyncController::directShareRequestReceived,
        &responder,
        [&](const QString& deviceId, const QString&, const QString&,
            const QString&, int, const QString& shareChannelId) {
            receivedDeviceId = deviceId;
            receivedChannelId = shareChannelId;
        });

    requester.connectToEndpoint(
        zinc::Uuid::generate(),
        QStringLiteral("localhost"),
        static_cast<uint16_t>(responder.listeningPort()),
        true,
        true);

    REQUIRE(spinUntil([&]() { return !responderId.is_nil(); }, 5000));
    REQUIRE(requester.sendDirectShareRequest(
        responderId, channelId, QStringLiteral("Alice")));
    REQUIRE(spinUntil([&]() { return receivedChannelId == channelId; }, 5000));

    bool responderSawDisconnect = false;
    QObject::connect(
        &responder, &zinc::ui::SyncController::peerDisconnected,
        &responder,
        [&](const QString& deviceId) {
            if (deviceId == receivedDeviceId) responderSawDisconnect = true;
        });
    requester.disconnectFromPeer(responderId);
    REQUIRE(spinUntil([&]() { return responderSawDisconnect; }, 5000));

    bool accepted = false;
    QObject::connect(
        &requester, &zinc::network::SyncManager::directShareResponseReceived,
        &requester,
        [&](const zinc::Uuid& peerId, const QString&, const QString& userName,
            bool responseAccepted, bool blocked, const QString&,
            const QString& shareChannelId, const QString&, uint16_t) {
            accepted = peerId == responderId &&
                       responseAccepted &&
                       !blocked &&
                       userName == QStringLiteral("Bob") &&
                       shareChannelId == channelId;
        });

    REQUIRE(responder.respondToDirectShare(
        receivedDeviceId, receivedChannelId, QStringLiteral("Bob"),
        true, false, {}));
    REQUIRE(spinUntil([&]() { return accepted; }, 5000));
}

TEST_CASE("SyncController: forwards sync warnings separately from errors", "[qml][sync]") {
    zinc::ui::SyncController controller;
    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);

    QSignalSpy errors(&controller, &zinc::ui::SyncController::error);
    QSignalSpy warnings(&controller, &zinc::ui::SyncController::warning);
    emit manager->warning(QStringLiteral("Sync warning: versions differ"));

    REQUIRE(warnings.size() == 1);
    REQUIRE(warnings.first().first().toString() == QStringLiteral("Sync warning: versions differ"));
    REQUIRE(errors.isEmpty());
}

TEST_CASE("SyncManager: direct share payloads work on an approved sync connection too",
          "[qml][sync][share]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();
    const auto channelId = QString::fromStdString(zinc::Uuid::generate().to_string());

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Workspace1"),
                 QStringLiteral("Laptop"), deviceA, QStringLiteral("Alice"));
    b.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Workspace1"),
                 QStringLiteral("Desktop"), deviceB, QStringLiteral("Bob"));
    a.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);
    b.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    if (!a.start(0) || !b.start(0) || a.listeningPort() == 0 || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool connectedA = false;
    bool approvedB = false;
    QObject::connect(&a, &zinc::network::SyncManager::peerConnected,
                     &a, [&](const zinc::Uuid& peerId) { if (peerId == deviceB) connectedA = true; });
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid& peerId, const QString&, const QString&, uint16_t, const QString&) {
                         if (peerId == deviceA) {
                             b.approvePeer(peerId, true);
                             approvedB = true;
                         }
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& peerId) { if (peerId == deviceA) approvedB = true; });

    int directPayloadsReceived = 0;
    QString receivedChannelId;
    QObject::connect(&b, &zinc::network::SyncManager::directSharePayloadReceived,
                     &b, [&](const zinc::Uuid& peerId, const QString& shareChannelId, const QByteArray&) {
                         if (peerId != deviceA) return;
                         ++directPayloadsReceived;
                         receivedChannelId = shareChannelId;
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("127.0.0.1"), b.listeningPort(), false, false);
    REQUIRE(spinUntil([&]() { return connectedA && approvedB; }, 5000));

    const QByteArray sharedPayload(
        R"({"kind":"directSharePages","sharedPages":[{"id":"shared-on-sync"}]})");
    REQUIRE(a.sendDirectSharePayload(
        deviceB, channelId,
        std::vector<uint8_t>(sharedPayload.begin(), sharedPayload.end())));
    REQUIRE(spinUntil([&]() { return directPayloadsReceived == 1; }, 5000));
    REQUIRE(receivedChannelId == channelId);
}
