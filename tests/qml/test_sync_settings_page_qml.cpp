#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: Sync settings have no workspace name", "[qml][settings][sync]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DevicesSettingsPage.qml"));
    REQUIRE(!qml.isEmpty());
    // Devices sync with their paired devices; there is no workspace to name or save.
    REQUIRE_FALSE(qml.contains(QStringLiteral("workspaceNameField")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("Save Workspace")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("Workspace name")));
    REQUIRE(qml.contains(QStringLiteral("label: qsTr(\"Enable sync\")")));
    REQUIRE(qml.contains(QStringLiteral("label: qsTr(\"Auto sync\")")));
    // Deletion records are kept forever (docs/page-trash-spec.md), so there is no limit to set.
    REQUIRE_FALSE(qml.contains(QStringLiteral("Deleted pages history")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("deletedPagesRetention")));
}
