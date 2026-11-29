#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSettings>
#include <QTcpServer>
#include <algorithm>
#include <functional>
#include <optional>
#include <thread>

#include "crypto/keys.hpp"
#include "network/loopback_sync_transport.hpp"
#include "network/sync_manager.hpp"
#include "ui/controllers/SyncController.hpp"
#include "ui/DataStore.hpp"

namespace {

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

TEST_CASE("SyncController: configure persists workspace and name", "[qml][sync]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/workspace_id"));
    settings.remove(QStringLiteral("sync/workspace_name"));
    settings.remove(QStringLiteral("sync/device_name"));

    zinc::ui::SyncController controller;
    REQUIRE(controller.configure(QStringLiteral("Shared Notes"),
                                 QStringLiteral("Test Device")));

    REQUIRE(settings.value(QStringLiteral("sync/workspace_id")).toString().isEmpty());
    REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() ==
            QStringLiteral("Shared Notes"));
    REQUIRE(settings.value(QStringLiteral("sync/device_name")).toString() ==
            QStringLiteral("Test Device"));
}

TEST_CASE("SyncController: tryAutoStart generates and persists a legacy name once", "[qml][sync]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/workspace_id"));
    settings.remove(QStringLiteral("sync/workspace_name"));
    settings.remove(QStringLiteral("sync/device_name"));

    zinc::network::LoopbackSyncTransport transport;
    QString generated;
    {
        zinc::ui::SyncController controller;
        controller.findChild<zinc::network::SyncManager*>()->attachLoopbackTransport(&transport);
        // No stored name is no longer an unconfigured state: sync always starts.
        REQUIRE(controller.tryAutoStart(QStringLiteral("Test Device")));
        REQUIRE(controller.isConfigured());
        generated = controller.legacyWorkspaceName();
        REQUIRE(generated.startsWith(QStringLiteral("zinc-")));
        REQUIRE(generated.size() == 13);
        REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() == generated);
    }
    zinc::ui::SyncController reopened;
    reopened.findChild<zinc::network::SyncManager*>()->attachLoopbackTransport(&transport);
    REQUIRE(reopened.tryAutoStart(QStringLiteral("Test Device")));
    REQUIRE(reopened.legacyWorkspaceName() == generated);
    settings.remove(QStringLiteral("sync/workspace_name"));
    settings.remove(QStringLiteral("sync/device_name"));
}

TEST_CASE("SyncController: tryAutoStart keeps a stored legacy name", "[qml][sync]") {
    QSettings settings;
    settings.setValue(QStringLiteral("sync/workspace_name"), QStringLiteral("Shared Notes"));
    settings.remove(QStringLiteral("sync/device_name"));

    zinc::network::LoopbackSyncTransport transport;
    zinc::ui::SyncController controller;
    controller.findChild<zinc::network::SyncManager*>()->attachLoopbackTransport(&transport);
    REQUIRE(controller.tryAutoStart(QStringLiteral("Test Device")));
    REQUIRE(controller.legacyWorkspaceName() == QStringLiteral("Shared Notes"));
    REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() == QStringLiteral("Shared Notes"));
    settings.remove(QStringLiteral("sync/workspace_name"));
}

TEST_CASE("SyncController: saveIdentity changes the device name and keeps the legacy name", "[qml][sync]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/workspace_id"));
    settings.remove(QStringLiteral("sync/workspace_name"));
    settings.remove(QStringLiteral("sync/device_name"));

    zinc::ui::SyncController controller;
    REQUIRE(controller.saveIdentity(QStringLiteral("Tablet")));
    const auto legacyName = controller.legacyWorkspaceName();
    REQUIRE(legacyName.startsWith(QStringLiteral("zinc-")));
    REQUIRE(controller.deviceName() == QStringLiteral("Tablet"));
    REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() == legacyName);
    REQUIRE(settings.value(QStringLiteral("sync/device_name")).toString() == QStringLiteral("Tablet"));

    REQUIRE(controller.saveIdentity(QStringLiteral("Phone")));
    REQUIRE(controller.legacyWorkspaceName() == legacyName);
    REQUIRE(settings.value(QStringLiteral("sync/device_name")).toString() == QStringLiteral("Phone"));
}

TEST_CASE("SyncController: no workspace name is exposed to QML", "[qml][sync]") {
    const auto* meta = &zinc::ui::SyncController::staticMetaObject;
    REQUIRE(meta->indexOfProperty("workspaceName") < 0);
    REQUIRE(meta->indexOfProperty("workspaceId") < 0);
    REQUIRE(meta->indexOfMethod("setWorkspaceName(QString)") < 0);
    REQUIRE(meta->indexOfMethod("configure(QString,QString)") < 0);
    REQUIRE(meta->indexOfMethod("startPairingListener(QString)") < 0);
    REQUIRE(meta->indexOfMethod("saveIdentity(QString)") >= 0);
}

TEST_CASE("SyncController: configureTransient does not persist workspace or device name", "[qml][sync]") {
    QSettings settings;
    settings.setValue(QStringLiteral("sync/workspace_name"), QStringLiteral("Saved Workspace"));
    settings.setValue(QStringLiteral("sync/device_name"), QStringLiteral("Saved Device"));

    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransient(QStringLiteral("Pairing Workspace"),
                                          QStringLiteral("Runtime Device")));

    REQUIRE(controller.legacyWorkspaceName() == QStringLiteral("Pairing Workspace"));
    REQUIRE(controller.deviceName() == QStringLiteral("Runtime Device"));
    REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() ==
            QStringLiteral("Saved Workspace"));
    REQUIRE(settings.value(QStringLiteral("sync/device_name")).toString() ==
            QStringLiteral("Saved Device"));
}

TEST_CASE("SyncController: started sync can shut down during destruction", "[qml][sync]") {
    zinc::network::LoopbackSyncTransport transport;
    {
        zinc::ui::SyncController controller;
        auto* manager = controller.findChild<zinc::network::SyncManager*>();
        REQUIRE(manager != nullptr);
        manager->attachLoopbackTransport(&transport);

        REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Shutdown Workspace"),
                                                       QStringLiteral("Shutdown Device")));
        REQUIRE(controller.startSync());
        REQUIRE(controller.isSyncing());
    }
}

TEST_CASE("SyncController: page snapshots are parsed asynchronously", "[qml][sync]") {
    zinc::ui::SyncController controller;
    controller.setApplyIncomingEnabled(false);
    QSignalSpy pagesSpy(&controller, &zinc::ui::SyncController::pageSnapshotReceivedPages);
    QSignalSpy rawSpy(&controller, &zinc::ui::SyncController::pageSnapshotReceived);
    QSignalSpy activitySpy(&controller, &zinc::ui::SyncController::syncActivityChanged);

    const QByteArray payload =
        R"({"workspaceProposal":"Workspace1","pages":[{"id":"page-1","title":"Hello"}],"attachments":[],"deletedPages":[],"notebooks":[],"deletedNotebooks":[]})";

    const bool invoked = QMetaObject::invokeMethod(
        &controller,
        "handleIncomingPageSnapshot",
        Qt::DirectConnection,
        Q_ARG(QByteArray, payload),
        Q_ARG(QJsonObject, QJsonObject{}));

    REQUIRE(invoked);
    REQUIRE(controller.syncActivity());
    REQUIRE(pagesSpy.count() == 0);
    REQUIRE(rawSpy.count() == 0);
    REQUIRE(spinUntil([&pagesSpy]() { return pagesSpy.count() == 1; }, 1000));
    REQUIRE(spinUntil([&rawSpy]() { return rawSpy.count() == 1; }, 1000));

    const auto arguments = pagesSpy.takeFirst();
    REQUIRE(arguments.size() == 1);
    const auto pages = arguments.constFirst().toList();
    REQUIRE(pages.size() == 1);
    REQUIRE(pages.constFirst().toMap().value(QStringLiteral("id")).toString() ==
            QStringLiteral("page-1"));

    const auto rawArguments = rawSpy.takeFirst();
    REQUIRE(rawArguments.size() == 1);
    const auto rawPayload = rawArguments.constFirst().toString();
    REQUIRE(rawPayload.contains(QStringLiteral("\"workspaceProposal\":\"Workspace1\"")));

    REQUIRE(controller.syncActivity());
    REQUIRE(spinUntil([&controller]() { return !controller.syncActivity(); }, 1500));
    REQUIRE(activitySpy.count() >= 2);
}

TEST_CASE("SyncController: stale discovered peers are removed after repeated connection failures", "[qml][sync]") {
    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Shared Notes"),
                                                   QStringLiteral("Desktop")));

    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager != nullptr);

    QTcpServer server;
    REQUIRE(server.listen(QHostAddress::LocalHost, 0));
    const auto closedPort = server.serverPort();
    server.close();

    const auto peerId = zinc::Uuid::generate();
    const auto peerIdText = QString::fromStdString(peerId.to_string());
    zinc::network::PeerInfo peer{
        .device_id = peerId,
        .device_name = QStringLiteral("Laptop"),
        .user_name = QStringLiteral("Raleigh"),
        .host = QHostAddress::LocalHost,
        .port = static_cast<uint16_t>(closedPort),
        .workspace_name = QStringLiteral("Shared Notes"),
        .protocol_version = zinc::network::DiscoveryService::PROTOCOL_VERSION
    };

    manager->peerDiscovered(peer);
    REQUIRE(controller.discoveredPeers().size() == 1);
    REQUIRE(controller.discoveredPeers().first().toMap().value(QStringLiteral("userName")).toString() ==
            QStringLiteral("Raleigh"));

    for (int attempt = 0; attempt < 2; ++attempt) {
        QSignalSpy disconnectedSpy(&controller, &zinc::ui::SyncController::peerDisconnected);
        controller.connectToPeer(peerIdText, QStringLiteral("127.0.0.1"), closedPort);
        REQUIRE(spinUntil([&disconnectedSpy]() { return disconnectedSpy.count() == 1; }, 1000));
        REQUIRE(controller.discoveredPeers().size() == 1);
    }

    QSignalSpy changedSpy(&controller, &zinc::ui::SyncController::discoveredPeersChanged);
    QSignalSpy disconnectedSpy(&controller, &zinc::ui::SyncController::peerDisconnected);
    controller.connectToPeer(peerIdText, QStringLiteral("127.0.0.1"), closedPort);

    REQUIRE(spinUntil([&disconnectedSpy]() { return disconnectedSpy.count() == 1; }, 1000));
    REQUIRE(spinUntil([&controller]() { return controller.discoveredPeers().isEmpty(); }, 1000));
    REQUIRE(changedSpy.count() >= 1);
}


TEST_CASE("SyncController: datastore replacement disconnects old workspace subscriptions", "[workspace][qml][sync][workspace-teardown]") {
    zinc::ui::SyncController controller;
    auto* original = qobject_cast<zinc::ui::DataStore*>(controller.dataStore());
    REQUIRE(original);
    zinc::ui::DataStore replacement;
    std::thread([&] { original->currentUserNameChanged(); }).join();
    controller.setDataStore(&replacement);
    REQUIRE(controller.configureTransientEphemeral("Replacement", "Device"));
    QSignalSpy configured(&controller, &zinc::ui::SyncController::configuredChanged);
    original->currentUserNameChanged();
    QCoreApplication::processEvents();
    REQUIRE(configured.isEmpty());
    replacement.currentUserNameChanged();
    REQUIRE(configured.count() == 1);
    REQUIRE(controller.legacyWorkspaceName() == "Replacement");
    std::thread([&] { replacement.currentUserNameChanged(); }).join();
    controller.setDataStore(nullptr);
    controller.setDataStore(&replacement);
    configured.clear();
    QCoreApplication::processEvents();
    REQUIRE(configured.isEmpty());
    controller.setDataStore(nullptr);
    configured.clear();
    replacement.currentUserNameChanged();
    REQUIRE(configured.isEmpty());
}

TEST_CASE("SyncController: workspace shutdown clears runtime state and preserves saved identity", "[workspace][qml][sync][workspace-teardown]") {
    QSettings settings;
    settings.setValue("sync/workspace_name", "Saved workspace");
    settings.setValue("sync/device_name", "Saved device");
    zinc::network::LoopbackSyncTransport transport;
    zinc::ui::SyncController controller;
    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    manager->attachLoopbackTransport(&transport);
    REQUIRE(controller.configureTransientEphemeral("Old workspace", "Old device"));
    REQUIRE(controller.startSync());
    controller.setPairingFlowActive(true);
    const auto* store = controller.dataStore();
    controller.stopSync();
    REQUIRE(controller.isConfigured());
    REQUIRE(controller.legacyWorkspaceName() == "Old workspace");
    REQUIRE(controller.pairingFlowActive());
    REQUIRE(controller.dataStore() == store);
    REQUIRE(controller.startSync());
    const auto peer = zinc::Uuid::generate();
    manager->peerDiscovered(zinc::network::PeerInfo{
        .device_id = peer, .device_name = "Old peer", .host = QHostAddress::LocalHost,
        .port = 47888, .workspace_name = "Old workspace",
        .protocol_version = zinc::network::DiscoveryService::PROTOCOL_VERSION});
    REQUIRE_FALSE(controller.discoveredPeers().isEmpty());
    manager->directShareRequestReceived(peer, "Old peer", "User", "127.0.0.1", 47888, "old-channel");
    REQUIRE(QMetaObject::invokeMethod(&controller, "shutdownWorkspaceSession"));
    REQUIRE_FALSE(controller.isSyncing());
    REQUIRE_FALSE(controller.isConfigured());
    REQUIRE_FALSE(controller.pairingFlowActive());
    REQUIRE_FALSE(controller.syncActivity());
    REQUIRE(controller.legacyWorkspaceName().isEmpty());
    REQUIRE(controller.deviceName().isEmpty());
    REQUIRE(controller.discoveredPeers().isEmpty());
    REQUIRE(controller.remoteCursors().isEmpty());
    REQUIRE(controller.dataStore() == nullptr);
    REQUIRE_FALSE(controller.startSync());
    REQUIRE_FALSE(controller.respondToDirectShare(QString::fromStdString(peer.to_string()),
        "old-channel", "User", true, false, ""));
    REQUIRE(settings.value("sync/workspace_name").toString() == "Saved workspace");
    REQUIRE(settings.value("sync/device_name").toString() == "Saved device");
    REQUIRE(QMetaObject::invokeMethod(&controller, "shutdownWorkspaceSession"));
    REQUIRE(controller.configureTransientEphemeral("New workspace", "New device"));
    REQUIRE(controller.startSync());
}

TEST_CASE("SyncController: disabling sync takes the device offline live and re-enabling reconnects", "[qml][sync][sync-enabled]") {
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());

    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    store->savePairedDevice(peerText, QStringLiteral("Phone"), QStringLiteral("Shared"));

    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), QStringLiteral("Shared"), QStringLiteral("Phone"), peerId);
    peer.setCompatibilityInfo(QString{}, zinc::ui::DataStore::kCurrentSchemaVersion);

    zinc::ui::SyncController controller;
    controller.setDataStore(store);
    REQUIRE(controller.syncEnabled());
    REQUIRE(controller.configureTransientEphemeral(QStringLiteral("Shared"), QStringLiteral("Laptop")));
    if (!controller.startSync() || !peer.start(0) || peer.listeningPort() == 0) {
        store->removePairedDevice(peerText);
        SKIP("TCP listen not permitted in this environment");
    }
    std::optional<zinc::Uuid> controllerId;
    QObject::connect(&peer, &zinc::network::SyncManager::peerApprovalRequired, &peer,
                     [&](const zinc::Uuid& id, const QString&, const QString&, uint16_t) {
                         controllerId = id;
                         peer.approvePeer(id, true);
                     });
    QObject::connect(&peer, &zinc::network::SyncManager::peerConnected, &peer,
                     [&](const zinc::Uuid& id) { controllerId = id; });
    QStringList received;
    QObject::connect(&peer, &zinc::network::SyncManager::pageSnapshotReceived, &peer,
                     [&](const QByteArray& payload, const QJsonObject&) { received << QString::fromUtf8(payload); });

    const auto controllerPort = controller.listeningPort();
    controller.connectToPeer(peerText, QStringLiteral("127.0.0.1"), peer.listeningPort());
    REQUIRE(spinUntil([&] { return controller.isPeerConnected(peerText) && controllerId.has_value()
                                   && peer.isPeerConnected(*controllerId); }, 5000));

    spinUntil([&] { return false; }, 500);  // let the initial exchange settle
    received.clear();

    // Off: live, the connection drops and the device stops listening.
    QSignalSpy enabledSpy(&controller, &zinc::ui::SyncController::syncEnabledChanged);
    controller.setSyncEnabled(false);
    REQUIRE(enabledSpy.count() == 1);
    REQUIRE_FALSE(controller.syncEnabled());
    REQUIRE_FALSE(controller.isSyncing());
    REQUIRE(spinUntil([&] { return !peer.isPeerConnected(*controllerId); }, 5000));
    REQUIRE_FALSE(controller.isPeerConnected(peerText));

    // Nothing starts it again behind the user's back, and the peer cannot reach it.
    REQUIRE_FALSE(controller.startSync());
    REQUIRE_FALSE(controller.tryAutoStart(QStringLiteral("Laptop")));
    REQUIRE_FALSE(controller.isSyncing());
    peer.connectToEndpoint(*controllerId, QStringLiteral("127.0.0.1"), controllerPort);
    REQUIRE_FALSE(spinUntil([&] { return peer.isPeerConnected(*controllerId); }, 700));

    // A change made while off, and nothing was pushed to the peer.
    const auto pageId = store->createPage(QStringLiteral("Made while sync was off"), QString{}, QString{}, 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    REQUIRE_FALSE(spinUntil([&] { return !received.isEmpty(); }, 500));

    // On again: reconnects to the paired device with no new pairing and offers the change
    // (the snapshot is a manifest listing the page; the peer pulls what it lacks).
    controller.setSyncEnabled(true);
    REQUIRE(controller.syncEnabled());
    REQUIRE(controller.isSyncing());
    controller.connectToPeer(peerText, QStringLiteral("127.0.0.1"), peer.listeningPort());
    REQUIRE(spinUntil([&] { return controller.isPeerConnected(peerText) && peer.isPeerConnected(*controllerId); }, 5000));
    REQUIRE(spinUntil([&] {
        return std::any_of(received.begin(), received.end(),
                           [&](const QString& p) { return p.contains(pageId); });
    }, 5000));
    REQUIRE(store->isDevicePaired(peerText));

    // And what the peer changed meanwhile is applied again.
    const auto incoming = QJsonDocument(QJsonObject{{QStringLiteral("pages"), QJsonArray{QJsonObject{
        {QStringLiteral("pageId"), QStringLiteral("sync-toggle-peer-page")},
        {QStringLiteral("title"), QStringLiteral("From the peer")},
        {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:00")}}}}}).toJson();
    peer.sendPageSnapshot(std::vector<uint8_t>(incoming.begin(), incoming.end()));
    REQUIRE(spinUntil([&] { return !store->getPage(QStringLiteral("sync-toggle-peer-page")).isEmpty(); }, 5000));
    store->removePairedDevice(peerText);
}
