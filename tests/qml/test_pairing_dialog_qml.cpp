#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QFile>
#include <QStringList>
#include <QUrl>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) {
        return;
    }
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: PairingDialog loads", "[qml]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "import Zinc 1.0\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: false\n"
        "    PairingDialog { anchors.centerIn: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PairingDialogHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }

    REQUIRE(component.status() == QQmlComponent::Ready);

    // Component load is enough to catch QML compile errors.
}

TEST_CASE("QML: PairingDialog pairs from available devices", "[qml]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/PairingDialog.qml"));
    REQUIRE(!contents.isEmpty());
    REQUIRE(contents.contains(QStringLiteral("syncController.discoveredPeers")));
    REQUIRE(contents.contains(QStringLiteral("requestDevicePairing(")));
    REQUIRE(contents.contains(QStringLiteral("text: qsTr(\"Pair\")")));
    REQUIRE(contents.contains(QStringLiteral("userName")));
    REQUIRE(contents.contains(QStringLiteral("deviceName")));
    REQUIRE_FALSE(contents.contains(QStringLiteral("Pairing Code")));
    REQUIRE_FALSE(contents.contains(QStringLiteral("Passphrase")));
    REQUIRE_FALSE(contents.contains(QStringLiteral("passphrase")));

    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(main.contains(QStringLiteral("id: incomingHostnamePairDialog")));
    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"Accept\")")));
    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"Don't Accept\")")));
    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"Block Device\")")));

    const auto devicesPage =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DevicesSettingsPage.qml"));
    REQUIRE(devicesPage.contains(QStringLiteral("text: qsTr(\"Pair from Available Devices\")")));
}
