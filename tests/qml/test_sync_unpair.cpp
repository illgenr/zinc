#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>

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

    a.connectToEndpoint(deviceB, QStringLiteral("localhost"), b.listeningPort());

    REQUIRE(spinUntil([&]() { return disconnectedOnA; }, 5000));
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

    b.setBlockedPeerIds({deviceA});

    REQUIRE(spinUntil([&]() { return b.connectedPeerCount() == 0; }, 5000));
}
