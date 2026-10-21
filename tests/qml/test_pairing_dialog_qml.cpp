#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QFile>
#include <QJSValue>
#include <QStringList>
#include <QUrl>

#include "ui/DataStore.hpp"
#include "ui/qml_types.hpp"

#include <memory>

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

TEST_CASE("QML: PairingDialog lists blocked devices so they can be paired again", "[qml][sync][unpair]") {
    registerTypesOnce();
    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    const auto blockedId = QStringLiteral("5b1f6a2e-0000-4000-8000-0000000000b1");
    store->addUnpairedDevice(blockedId, QStringLiteral("Laptop"), QStringLiteral("192.168.1.15"));

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        import Zinc 1.0
        ApplicationWindow {
            width: 800; height: 600; visible: false
            QtObject {
                id: fakeSync
                property var discoveredPeers: [
                    { deviceId: "5b1f6a2e-0000-4000-8000-0000000000b1", deviceName: "Laptop",
                      userName: "Raleigh", host: "192.168.1.15", port: 47888 }
                ]
                signal pairingResponseReceived(string deviceId, bool accepted, string reason, string workspaceId)
                signal blockedByPeer(string deviceId, string deviceName)
                signal error(string message)
            }
            PairingDialog { objectName: "pairingDialog"; externalSyncController: fakeSync }
        }
    )QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PairingDialogBlockedHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* dialog = root->findChild<QObject*>(QStringLiteral("pairingDialog"));
    REQUIRE(dialog);
    REQUIRE(QMetaObject::invokeMethod(dialog, "refreshDevices"));
    auto* devices = dialog->findChild<QObject*>(QStringLiteral("pairingDevices"));
    REQUIRE(devices);
    REQUIRE(devices->property("count").toInt() == 1);
    QJSValue entry;
    REQUIRE(QMetaObject::invokeMethod(devices, "get", Q_RETURN_ARG(QJSValue, entry), Q_ARG(int, 0)));
    CHECK(entry.property(QStringLiteral("deviceId")).toString() == blockedId);
    CHECK(entry.property(QStringLiteral("blocked")).toBool());

    store->removeUnpairedDevice(blockedId);
}
