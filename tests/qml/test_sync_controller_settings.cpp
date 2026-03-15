#include <catch2/catch_test_macros.hpp>

#include <QSettings>

#include "ui/controllers/SyncController.hpp"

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
