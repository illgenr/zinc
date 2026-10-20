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

TEST_CASE("QML: Sync settings expose explicit workspace save controls", "[qml][settings][sync]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/SyncSettingsPage.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("function saveIdentity()")));
    REQUIRE(qml.contains(QStringLiteral("id: workspaceNameField")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Save Workspace\")")));
    REQUIRE(qml.contains(QStringLiteral("statusMessage")));
    REQUIRE(qml.contains(QStringLiteral("page.syncController.saveIdentity")));
}
