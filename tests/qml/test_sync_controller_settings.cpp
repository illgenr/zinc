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
