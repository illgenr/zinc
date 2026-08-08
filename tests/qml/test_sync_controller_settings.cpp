#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSettings>
#include <QTcpServer>
#include <functional>

#include "network/loopback_sync_transport.hpp"
#include "ui/controllers/SyncController.hpp"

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

TEST_CASE("SyncController: workspace name updates in place", "[qml][sync]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/workspace_id"));
    settings.remove(QStringLiteral("sync/workspace_name"));
    settings.remove(QStringLiteral("sync/device_name"));

    zinc::ui::SyncController controller;
    REQUIRE(controller.configure(QStringLiteral("Shared Notes"),
                                 QStringLiteral("Test Device")));

    controller.setWorkspaceName(QStringLiteral("Team Notes"));

    REQUIRE(controller.workspaceName() == QStringLiteral("Team Notes"));
    REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() ==
            QStringLiteral("Team Notes"));
}

TEST_CASE("SyncController: saveIdentity persists workspace and device name together", "[qml][sync]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/workspace_id"));
    settings.remove(QStringLiteral("sync/workspace_name"));
    settings.remove(QStringLiteral("sync/device_name"));

    zinc::ui::SyncController controller;
    REQUIRE(controller.saveIdentity(QStringLiteral("Shared Notes"),
                                    QStringLiteral("Tablet")));

    REQUIRE(controller.workspaceName() == QStringLiteral("Shared Notes"));
    REQUIRE(controller.deviceName() == QStringLiteral("Tablet"));
    REQUIRE(settings.value(QStringLiteral("sync/workspace_name")).toString() ==
            QStringLiteral("Shared Notes"));
    REQUIRE(settings.value(QStringLiteral("sync/device_name")).toString() ==
            QStringLiteral("Tablet"));
}

TEST_CASE("SyncController: configureTransient does not persist workspace or device name", "[qml][sync]") {
    QSettings settings;
    settings.setValue(QStringLiteral("sync/workspace_name"), QStringLiteral("Saved Workspace"));
    settings.setValue(QStringLiteral("sync/device_name"), QStringLiteral("Saved Device"));

    zinc::ui::SyncController controller;
    REQUIRE(controller.configureTransient(QStringLiteral("Pairing Workspace"),
                                          QStringLiteral("Runtime Device")));

    REQUIRE(controller.workspaceName() == QStringLiteral("Pairing Workspace"));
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
