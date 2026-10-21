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

TEST_CASE("QML: SyncConflictDialog footer buttons use themed colors", "[qml][sync][dialog]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SyncConflictDialog.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Try merge\")")));
    REQUIRE(qml.contains(QStringLiteral("visible: mergePreview && mergePreview.kind === \"clean\"")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("if (!enabled) return")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Keep %1\").arg(localDeviceName)")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Keep %1\").arg(remoteDeviceName)")));
    REQUIRE(qml.contains(QStringLiteral("color: ThemeManager.text")));
    REQUIRE(qml.contains(QStringLiteral("color: parent.pressed ? ThemeManager.surfaceActive")));
    REQUIRE(qml.contains(QStringLiteral(": parent.hovered ? ThemeManager.surfaceHover")));
    REQUIRE(qml.contains(QStringLiteral(": ThemeManager.surface")));
    REQUIRE(qml.contains(QStringLiteral("border.color: parent.visualFocus ? ThemeManager.accent : ThemeManager.border")));
}

TEST_CASE("QML: SyncConflictDialog identifies the conflicted page", "[qml][sync][dialog]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SyncConflictDialog.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("readonly property string pageName")));
    REQUIRE(qml.contains(QStringLiteral("readonly property string conflictMessage")));
    REQUIRE(qml.contains(QStringLiteral("root.conflictMessage")));
}
