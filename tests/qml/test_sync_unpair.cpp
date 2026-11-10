#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>

#include <functional>
#include <memory>
#include <optional>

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

struct ConnectedPair {
    bool connectedA = false;
    bool connectedB = false;
};

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

// The unpaired blocklist intentionally survives resetDatabase, so tests must
// clear it explicitly to stay order/run independent.
void clearUnpairedDevices(zinc::ui::DataStore& store) {
    for (const auto& entry : store.getUnpairedDevices()) {
        store.removeUnpairedDevice(entry.toMap().value(QStringLiteral("deviceId")).toString());
    }
}

ConnectedPair connectTrustedPair(zinc::network::SyncManager& a,
                                 zinc::network::SyncManager& b,
                                 const zinc::Uuid& deviceA,
                                 const zinc::Uuid& deviceB) {
    auto state = std::make_shared<ConnectedPair>();

    QObject::connect(&a, &zinc::network::SyncManager::peerConnected,
                     &a, [state, deviceB](const zinc::Uuid& peerId) {
                         if (peerId == deviceB) state->connectedA = true;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&b](const zinc::Uuid& peerId,
                              const QString&, const QString&, uint16_t) {
                         b.approvePeer(peerId, true);
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [state, deviceA](const zinc::Uuid& peerId) {
                         if (peerId == deviceA) state->connectedB = true;
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());
    spinUntil([state]() { return state->connectedA && state->connectedB; }, 5000);
    return *state;
}

} // namespace

TEST_CASE("SyncManager: sendUnpair notifies the connected peer", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool unpairedSeen = false;
    QObject::connect(&b, &zinc::network::SyncManager::peerUnpaired,
                     &b, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceA) unpairedSeen = true;
                     });

    const auto connected = connectTrustedPair(a, b, deviceA, deviceB);
    REQUIRE(connected.connectedA);
    REQUIRE(connected.connectedB);

    a.sendUnpair(deviceB);

    REQUIRE(spinUntil([&]() { return unpairedSeen; }, 5000));
}

TEST_CASE("SyncManager: blocked peer hello is disconnected without approval prompt", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    b.setBlockedPeerIds({deviceA});

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    bool approvalRequested = false;
    bool peerConnectedOnB = false;
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&](const zinc::Uuid&, const QString&, const QString&, uint16_t) {
                         approvalRequested = true;
                     });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid&) {
                         peerConnectedOnB = true;
                     });

    bool disconnectedOnA = false;
    QObject::connect(&a, &zinc::network::SyncManager::peerDisconnected,
                     &a, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceB) disconnectedOnA = true;
                     });

    bool unpairedOnA = false;
    QObject::connect(&a, &zinc::network::SyncManager::peerUnpaired,
                     &a, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceB) unpairedOnA = true;
                     });

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return disconnectedOnA; }, 5000));
    // The blocked side learns it was unpaired, so it stops reconnecting to a peer that refuses it.
    REQUIRE(unpairedOnA);
    REQUIRE_FALSE(approvalRequested);
    REQUIRE_FALSE(peerConnectedOnB);
    REQUIRE(b.connectedPeerCount() == 0);
}

TEST_CASE("SyncController: unpairDevice removes pairing and blocks the device", "[qml][sync][unpair]") {
    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);

    const auto deviceId = QString::fromStdString(zinc::Uuid::generate().to_string());
    store->savePairedDevice(deviceId, QStringLiteral("Tablet"), QStringLiteral("Workspace1"));
    store->updatePairedDeviceEndpoint(deviceId, QStringLiteral("192.168.1.30"), 47888);

    zinc::ui::SyncController controller;
    controller.unpairDevice(deviceId);

    bool stillPaired = false;
    for (const auto& entry : store->getPairedDevices()) {
        if (entry.toMap().value(QStringLiteral("deviceId")).toString() == deviceId) {
            stillPaired = true;
        }
    }
    REQUIRE_FALSE(stillPaired);

    REQUIRE(store->isDeviceUnpaired(deviceId));
    const auto unpaired = store->getUnpairedDevices();
    REQUIRE(unpaired.size() == 1);
    const auto entry = unpaired.constFirst().toMap();
    REQUIRE(entry.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Tablet"));
    REQUIRE(entry.value(QStringLiteral("lastHost")).toString() == QStringLiteral("192.168.1.30"));
}

TEST_CASE("SyncController: remote unpair removes local pairing without blocking", "[qml][sync][unpair]") {
    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);

    const auto peerUuid = zinc::Uuid::generate();
    const auto deviceId = QString::fromStdString(peerUuid.to_string());
    store->savePairedDevice(deviceId, QStringLiteral("Phone"), QStringLiteral("Workspace1"));

    zinc::ui::SyncController controller;
    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager != nullptr);

    emit manager->peerUnpaired(peerUuid);

    bool stillPaired = false;
    for (const auto& entry : store->getPairedDevices()) {
        if (entry.toMap().value(QStringLiteral("deviceId")).toString() == deviceId) {
            stillPaired = true;
        }
    }
    REQUIRE_FALSE(stillPaired);
    // The peer initiated the unpair; this side must stay free to re-pair later.
    REQUIRE_FALSE(store->isDeviceUnpaired(deviceId));
}

TEST_CASE("SyncController: remote unpair notifies only for a paired device", "[qml][sync][unpair]") {
    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);

    const auto pairedUuid = zinc::Uuid::generate();
    const auto pairedId = QString::fromStdString(pairedUuid.to_string());
    store->savePairedDevice(pairedId, QStringLiteral("Phone"), QStringLiteral("Workspace1"));
    REQUIRE(store->isDevicePaired(pairedId));

    zinc::ui::SyncController controller;
    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager != nullptr);

    QStringList notices;
    QObject::connect(&controller, &zinc::ui::SyncController::pairingRemovedByPeer,
                     &controller, [&](const QString& deviceId, const QString& deviceName) {
                         notices.append(deviceId + QStringLiteral("|") + deviceName);
                     });
    QStringList blockedBy;
    QObject::connect(&controller, &zinc::ui::SyncController::blockedByPeer,
                     &controller, [&](const QString& deviceId, const QString&) {
                         blockedBy.append(deviceId);
                     });

    // An unpaired device refusing us (e.g. while we ask to pair) means it has blocked us.
    const auto strangerUuid = zinc::Uuid::generate();
    emit manager->peerUnpaired(strangerUuid);
    REQUIRE(notices.isEmpty());
    REQUIRE(blockedBy == QStringList{QString::fromStdString(strangerUuid.to_string())});

    emit manager->peerUnpaired(pairedUuid);
    REQUIRE(notices == QStringList{pairedId + QStringLiteral("|Phone")});
    REQUIRE_FALSE(store->isDevicePaired(pairedId));

    // A repeated Unpair (the peer also refuses the next Hello) must not notify twice.
    emit manager->peerUnpaired(pairedUuid);
    REQUIRE(notices.size() == 1);
}

TEST_CASE("SyncController: pairing with a blocked device unblocks it", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);

    const auto deviceId = QString::fromStdString(zinc::Uuid::generate().to_string());
    store->addUnpairedDevice(deviceId, QStringLiteral("Laptop"), QStringLiteral("192.168.1.15"));
    REQUIRE(store->isDeviceUnpaired(deviceId));

    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Workspace1"), QStringLiteral("Phone")));
    if (!controller.startSync()) {
        SKIP("TCP listen not permitted in this environment");
    }

    // Asking to pair is an explicit choice to trust the device again.
    REQUIRE(controller.requestDevicePairing(deviceId, QStringLiteral("127.0.0.1"), 1));
    REQUIRE_FALSE(store->isDeviceUnpaired(deviceId));
    clearUnpairedDevices(*store);
}

TEST_CASE("SyncController: requestDevicePairing delivers the request over TCP", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);

    const auto peerId = zinc::Uuid::generate();
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Workspace1"),
                    QStringLiteral("Phone"), peerId);
    peer.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);

    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Workspace1"), QStringLiteral("Laptop")));
    if (!controller.startSync() || !peer.start(0) || peer.listeningPort() == 0) {
        SKIP("TCP listen not permitted in this environment");
    }

    bool requestSeen = false;
    QObject::connect(&peer, &zinc::network::SyncManager::pairingRequestReceived,
                     &peer, [&](const zinc::Uuid&, const QString&, const QString&, uint16_t, const QString&) {
                         requestSeen = true;
                     });

    // The pairing-only connection is never approved, yet the request must still be sent on it.
    REQUIRE(controller.requestDevicePairing(QString::fromStdString(peerId.to_string()),
                                            QStringLiteral("127.0.0.1"), peer.listeningPort()));
    REQUIRE(spinUntil([&]() { return requestSeen; }, 5000));
}

TEST_CASE("SyncController: an accepted pairing response saves the paired device", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);
    const auto previousUserName = store->currentUserName();
    store->setCurrentUserName(QStringLiteral("Raleigh"));

    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Workspace1"),
                    QStringLiteral("Phone"), peerId);
    peer.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);

    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Workspace1"), QStringLiteral("Laptop")));
    if (!controller.startSync() || !peer.start(0) || peer.listeningPort() == 0) {
        store->setCurrentUserName(previousUserName);
        SKIP("TCP listen not permitted in this environment");
    }

    std::optional<zinc::Uuid> requester;
    QString requesterUserName;
    QObject::connect(&peer, &zinc::network::SyncManager::pairingRequestReceived,
                     &peer, [&](const zinc::Uuid& id, const QString&, const QString&, uint16_t,
                                const QString&, const QString& userName) {
                         requester = id;
                         requesterUserName = userName;
                     });

    REQUIRE(controller.requestDevicePairing(peerText, QStringLiteral("127.0.0.1"), peer.listeningPort()));
    REQUIRE(spinUntil([&]() { return requester.has_value(); }, 5000));
    REQUIRE(requesterUserName == QStringLiteral("Raleigh"));

    // Nothing in the UI is listening; the controller must still remember the device it asked to
    // pair with, or its next connection is treated as an unknown peer.
    peer.sendPairingResponse(*requester, true, QString{}, QStringLiteral("Workspace1"));
    REQUIRE(spinUntil([&]() { return store->isDevicePaired(peerText); }, 5000));

    QVariantMap saved;
    for (const auto& entry : store->getPairedDevices()) {
        if (entry.toMap().value(QStringLiteral("deviceId")).toString() == peerText) saved = entry.toMap();
    }
    REQUIRE(saved.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Phone"));
    REQUIRE(saved.value(QStringLiteral("workspaceId")).toString() == QStringLiteral("Workspace1"));
    REQUIRE(saved.value(QStringLiteral("host")).toString() == QStringLiteral("127.0.0.1"));
    REQUIRE(saved.value(QStringLiteral("port")).toInt() == peer.listeningPort());

    store->removePairedDevice(peerText);
    store->setCurrentUserName(previousUserName);
}

TEST_CASE("SyncController: requestDevicePairingByHost pairs with a device known only by its network name", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);

    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    zinc::network::SyncManager peer;
    // A device that has not joined this workspace yet, as when pairing a new device.
    peer.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Other workspace"),
                    QStringLiteral("Phone"), peerId);
    peer.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);

    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Workspace1"), QStringLiteral("Laptop")));
    if (!controller.startSync() || !peer.start(0) || peer.listeningPort() == 0) {
        SKIP("TCP listen not permitted in this environment");
    }

    REQUIRE_FALSE(controller.requestDevicePairingByHost(QStringLiteral("  "), peer.listeningPort()));
    REQUIRE_FALSE(controller.requestDevicePairingByHost(QStringLiteral("localhost"), 0));

    QStringList resolved;
    QObject::connect(&controller, &zinc::ui::SyncController::pairingHostResolved, &controller,
                     [&](const QString& host, int port, const QString& deviceId, const QString& deviceName) {
                         resolved << QStringLiteral("%1:%2|%3|%4").arg(host).arg(port).arg(deviceId, deviceName);
                     });
    std::optional<zinc::Uuid> requester;
    QObject::connect(&peer, &zinc::network::SyncManager::pairingRequestReceived,
                     &peer, [&](const zinc::Uuid& id, const QString&, const QString&, uint16_t,
                                const QString&, const QString&) {
                         requester = id;
                     });

    // The device ID is not known up front; it is learned from the Hello on the hostname connection.
    REQUIRE(controller.requestDevicePairingByHost(QStringLiteral(" localhost "), peer.listeningPort()));
    REQUIRE(spinUntil([&]() { return requester.has_value(); }, 5000));
    REQUIRE(resolved == QStringList{QStringLiteral("localhost:%1|%2|Phone").arg(peer.listeningPort()).arg(peerText)});

    peer.sendPairingResponse(*requester, true, QString{}, QStringLiteral("Workspace1"));
    REQUIRE(spinUntil([&]() { return store->isDevicePaired(peerText); }, 5000));

    // The typed name is kept as the preferred endpoint so reconnects survive address changes.
    QVariantMap saved;
    for (const auto& entry : store->getPairedDevices()) {
        if (entry.toMap().value(QStringLiteral("deviceId")).toString() == peerText) saved = entry.toMap();
    }
    REQUIRE(saved.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Phone"));
    REQUIRE(saved.value(QStringLiteral("host")).toString() == QStringLiteral("localhost"));
    REQUIRE(saved.value(QStringLiteral("port")).toInt() == peer.listeningPort());

    store->removePairedDevice(peerText);
}

TEST_CASE("QML: blocking a share request never blocks a paired sync device", "[qml][sync][unpair]") {
    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainQml.isEmpty());

    const auto dialogStart = mainQml.indexOf(QStringLiteral("id: incomingDirectShareDialog"));
    const auto dialogEnd = mainQml.indexOf(QStringLiteral("id: incomingPairDialog"), dialogStart);
    REQUIRE(dialogStart >= 0);
    REQUIRE(dialogEnd > dialogStart);
    const auto dialog = mainQml.mid(dialogStart, dialogEnd - dialogStart);

    REQUIRE(dialog.contains(QStringLiteral("DataStore.isDevicePaired(deviceId)")));
    REQUIRE(dialog.contains(QStringLiteral("if (blocked && !fromPairedDevice)")));
    REQUIRE(dialog.contains(QStringLiteral("visible: !incomingDirectShareDialog.fromPairedDevice")));
}

TEST_CASE("QML: DevicesSettingsPage routes removals through unpairDevice and lists blocked devices", "[qml][sync][unpair]") {
    const auto pageQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DevicesSettingsPage.qml"));
    REQUIRE(!pageQml.isEmpty());

    REQUIRE(pageQml.contains(QStringLiteral("function unpairDevice(deviceId)")));
    REQUIRE(pageQml.contains(QStringLiteral("page.syncController.unpairDevice(deviceId)")));
    REQUIRE(!pageQml.contains(QStringLiteral("onClicked: DataStore.removePairedDevice(deviceId)")));
    REQUIRE(!pageQml.contains(QStringLiteral("onClicked: DataStore.clearPairedDevices()")));
    REQUIRE(pageQml.contains(QStringLiteral("DataStore.removeUnpairedDevice(")));
    REQUIRE(pageQml.contains(QStringLiteral("title: qsTr(\"Blocked Devices\")")));
}

TEST_CASE("QML: Main repair dialog unpairs through the sync controller", "[qml][sync][unpair]") {
    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainQml.isEmpty());

    const auto removePairingStart = mainQml.indexOf(QStringLiteral("text: qsTr(\"Remove Pairing\")"));
    const auto removePairingEnd = mainQml.indexOf(QStringLiteral("text: qsTr(\"Use Peer Workspace\")"),
                                                   removePairingStart);
    REQUIRE(removePairingStart >= 0);
    REQUIRE(removePairingEnd > removePairingStart);

    const auto removePairingButton =
        mainQml.mid(removePairingStart, removePairingEnd - removePairingStart);
    REQUIRE(removePairingButton.contains(
        QStringLiteral("rejectRepairUntilManual(repairRequiredDialog.pairedDeviceId)")));
    REQUIRE(removePairingButton.contains(
        QStringLiteral("appSyncController.unpairDevice(repairRequiredDialog.pairedDeviceId)")));
    REQUIRE_FALSE(removePairingButton.contains(
        QStringLiteral("clearRepairRejection(repairRequiredDialog.pairedDeviceId)")));
}

TEST_CASE("SyncManager: setBlockedPeerIds disconnects an existing connection", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.setTrustedPeerIds({deviceB});
    b.setTrustedPeerIds({deviceA});

    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device A"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Device B"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    const auto connected = connectTrustedPair(a, b, deviceA, deviceB);
    REQUIRE(connected.connectedA);
    REQUIRE(connected.connectedB);
    REQUIRE(b.connectedPeerCount() == 1);

    bool unpairedOnA = false;
    QObject::connect(&a, &zinc::network::SyncManager::peerUnpaired,
                     &a, [&](const zinc::Uuid& peerId) {
                         if (peerId == deviceB) unpairedOnA = true;
                     });

    b.setBlockedPeerIds({deviceA});

    REQUIRE(spinUntil([&]() { return b.connectedPeerCount() == 0; }, 5000));
    REQUIRE(spinUntil([&]() { return unpairedOnA; }, 5000));
}

TEST_CASE("SyncManager: an unconfigured device browses for devices without advertising", "[qml][sync][unconfigured-pairing]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");

    zinc::network::SyncManager manager;
    manager.initialize(zinc::crypto::generate_keypair(), QString{}, QStringLiteral("Phone"), zinc::Uuid::generate());
    if (!manager.start(0) || manager.listeningPort() == 0) {
        SKIP("TCP listen not permitted in this environment");
    }

    REQUIRE(manager.discovery()->isBrowsing());
    REQUIRE_FALSE(manager.discovery()->isAdvertising());
    manager.stop();
    REQUIRE_FALSE(manager.discovery()->isBrowsing());
}

TEST_CASE("SyncController: an unconfigured device joins the workspace of the device it pairs with", "[qml][sync][unconfigured-pairing]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    clearUnpairedDevices(*store);
    const auto clearSyncSettings = [store]() {
        auto settings = store->syncSettingsPath().isEmpty()
            ? std::make_unique<QSettings>()
            : std::make_unique<QSettings>(store->syncSettingsPath(), QSettings::IniFormat);
        settings->remove(QStringLiteral("sync/workspace_name"));
        settings->remove(QStringLiteral("sync/device_name"));
    };
    clearSyncSettings();

    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Workspace1"),
                    QStringLiteral("Laptop"), peerId);
    peer.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);

    zinc::ui::SyncController controller;
    if (!controller.startPairingListener(QStringLiteral("Phone")) || !peer.start(0) || peer.listeningPort() == 0) {
        SKIP("TCP listen not permitted in this environment");
    }
    REQUIRE(controller.workspaceId().isEmpty());

    std::optional<zinc::Uuid> requester;
    QString requestedWorkspace;
    QObject::connect(&peer, &zinc::network::SyncManager::pairingRequestReceived,
                     &peer, [&](const zinc::Uuid& id, const QString&, const QString&, uint16_t,
                                const QString& workspace) {
                         requester = id;
                         requestedWorkspace = workspace;
                     });

    REQUIRE(controller.requestDevicePairing(peerText, QStringLiteral("127.0.0.1"), peer.listeningPort()));
    REQUIRE(spinUntil([&]() { return requester.has_value(); }, 5000));
    // The request asks to join the receiver's workspace rather than proposing an empty one.
    REQUIRE(requestedWorkspace == QStringLiteral("Workspace1"));
    // The receiver knows the requester by its real ID (from its Hello), so it pairs the right device.
    REQUIRE(peer.isPeerReadyForPairing(*requester));

    peer.sendPairingResponse(*requester, true, QString{}, QStringLiteral("Workspace1"));
    REQUIRE(spinUntil([&]() {
        return controller.workspaceId() == QStringLiteral("Workspace1") && controller.isSyncing() &&
               store->isDevicePaired(peerText);
    }, 5000));

    QVariantMap saved;
    for (const auto& entry : store->getPairedDevices()) {
        if (entry.toMap().value(QStringLiteral("deviceId")).toString() == peerText) saved = entry.toMap();
    }
    REQUIRE(saved.value(QStringLiteral("workspaceId")).toString() == QStringLiteral("Workspace1"));

    controller.stopSync();
    store->removePairedDevice(peerText);
    clearSyncSettings();
}

TEST_CASE("SyncManager: a join request to a device without a workspace is rejected", "[qml][sync][unconfigured-pairing]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto idA = zinc::Uuid::generate();
    const auto idB = zinc::Uuid::generate();
    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.initialize(zinc::crypto::generate_keypair(), QString{}, QStringLiteral("Phone"), idA);
    b.initialize(zinc::crypto::generate_keypair(), QString{}, QStringLiteral("Tablet"), idB);
    a.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);
    b.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);
    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen not permitted in this environment");
    }

    bool requestSeen = false;
    std::optional<bool> accepted;
    QObject::connect(&b, &zinc::network::SyncManager::pairingRequestReceived,
                     &b, [&](const zinc::Uuid&) { requestSeen = true; });
    QObject::connect(&a, &zinc::network::SyncManager::pairingResponseReceived,
                     &a, [&](const zinc::Uuid&, bool ok) { accepted = ok; });

    a.connectToEndpoint(idB, QStringLiteral("127.0.0.1"), b.listeningPort(), false, true);
    REQUIRE(spinUntil([&]() { return a.isPeerReadyForPairing(idB); }, 5000));
    a.sendPairingRequest(idB, QString{});

    REQUIRE(spinUntil([&]() { return accepted.has_value(); }, 5000));
    REQUIRE_FALSE(*accepted);
    REQUIRE_FALSE(requestSeen);
}

// Pairing runs over a pairing-only connection that never carries sync data. Once the devices
// trust each other, a sync connect must replace it; otherwise the open pairing connection makes
// every connect a no-op and the devices only sync after one of them restarts.
TEST_CASE("SyncManager: a sync connect after pairing replaces the pairing-only connection", "[qml][sync][unpair]") {
    EnvVarGuard discoveryGuard("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    const auto workspaceName = QStringLiteral("Shared Notes");
    const auto deviceA = zinc::Uuid::generate();
    const auto deviceB = zinc::Uuid::generate();

    zinc::network::SyncManager a;
    zinc::network::SyncManager b;
    a.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Phone"), deviceA);
    b.initialize(zinc::crypto::generate_keypair(), workspaceName, QStringLiteral("Mac"), deviceB);

    if (!a.start(0) || !b.start(0) || b.listeningPort() == 0) {
        SKIP("TCP listen/connect not permitted in this environment");
    }

    // The pairing request goes out over a pairing-only connection.
    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort(), false, true);
    REQUIRE(spinUntil([&]() {
        return a.isPeerReadyForPairing(deviceB) && b.isPeerReadyForPairing(deviceA);
    }, 5000));
    REQUIRE_FALSE(a.isPeerConnected(deviceB));

    // While the request is pending, a sync connect to the (already trusted) device keeps the
    // pairing connection open.
    a.setTrustedPeerIds({deviceB});
    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    REQUIRE(a.isPeerReadyForPairing(deviceB));
    REQUIRE_FALSE(a.isPeerConnected(deviceB));

    // The pairing is accepted: both sides save it, and the accepting side approves the peer.
    bool responseSeen = false;
    QObject::connect(&a, &zinc::network::SyncManager::pairingResponseReceived,
                     &a, [&](const zinc::Uuid& peerId, bool accepted, const QString&, const QString&) {
                         if (peerId == deviceB && accepted) responseSeen = true;
                     });
    b.sendPairingResponse(deviceA, true, QString{}, workspaceName);
    b.setTrustedPeerIds({deviceA});
    b.approvePeer(deviceA, true);
    REQUIRE(spinUntil([&]() { return responseSeen; }, 5000));

    bool connectedA = false;
    bool connectedB = false;
    QObject::connect(&a, &zinc::network::SyncManager::peerConnected,
                     &a, [&](const zinc::Uuid& peerId) { if (peerId == deviceB) connectedA = true; });
    QObject::connect(&b, &zinc::network::SyncManager::peerConnected,
                     &b, [&](const zinc::Uuid& peerId) { if (peerId == deviceA) connectedB = true; });
    // Discovery is off here, so the inbound side asks; on a LAN the discovered peer needs no prompt.
    QObject::connect(&b, &zinc::network::SyncManager::peerApprovalRequired,
                     &b, [&b](const zinc::Uuid& peerId, const QString&, const QString&, uint16_t) {
                         b.approvePeer(peerId, true);
                     });

    // Autoconnect asks for a sync connection to the now-paired device.
    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return connectedA && connectedB; }, 5000));
    REQUIRE(a.isPeerConnected(deviceB));
    REQUIRE(b.isPeerConnected(deviceA));
}
