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

TEST_CASE("QML: Devices settings connect action reports reachability", "[qml][settings][devices]") {
    const auto settingsDialogQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    REQUIRE(!settingsDialogQml.isEmpty());
    REQUIRE(settingsDialogQml.contains(QStringLiteral("id: connectResultDialog")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function startConnectProbe(")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function resolveConnectProbe(")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("connectResultDialog.title = qsTr(\"Checking Device\")")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("connectToPeer: function(deviceId, deviceName, host, port)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("syncController: root.syncController")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function onPeerDisconnected(deviceId)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function logConnectProbe(eventName, details)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function onPageSnapshotReceived(")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function onPageSnapshotReceivedPages(")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("const paired = (function() {")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("root.syncController.connectToPeer(deviceId, host, port)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("connectProbePending.mode !== \"pair\"")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function onPairingResponseReceived(deviceId, accepted, reason)")));
    // Every discovered device is listed, whatever legacy workspace name it advertises.
    REQUIRE_FALSE(settingsDialogQml.contains(QStringLiteral("workspaceName")));
    REQUIRE_FALSE(settingsDialogQml.contains(QStringLiteral("onPeerWorkspaceMismatch")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("root.syncController.requestDevicePairing(deviceId, host, port)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("pending.mode === \"pair\" ? qsTr(\"Device Paired\") : qsTr(\"Device Reachable\")")));
}

TEST_CASE("QML: Available devices prefer paired device names", "[qml][settings][devices]") {
    const auto settingsDialogQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    const auto devicesPageQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DevicesSettingsPage.qml"));
    REQUIRE(!settingsDialogQml.isEmpty());
    REQUIRE(!devicesPageQml.isEmpty());
    REQUIRE(settingsDialogQml.contains(QStringLiteral("pairedDeviceName: pairedNames[d.deviceId] ? pairedNames[d.deviceId] : \"\"")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function onPairedDevicesChanged()")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("refreshAvailableDevices()")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("if (pairedName && pairedName !== \"\") return Placeholders.deviceName(pairedName)")));
}

TEST_CASE("QML: Devices settings identifies share contacts", "[qml][settings][devices][share]") {
    const auto devicesPageQml =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DevicesSettingsPage.qml"));
    REQUIRE(!devicesPageQml.isEmpty());
    REQUIRE(devicesPageQml.contains(QStringLiteral("property var sharedUserDevices: []")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("DataStore.getSharedUsers()")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("title: qsTr(\"Share Contacts\")")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("objectName: \"addShareContactButton\"")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("objectName: \"sharedUserDeviceIcon\"")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("glyph: \"\\u2194\"")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("glyphItem.color: ThemeManager.accent")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("DataStore.removeSharedContact(modelData.contactId)")));
}

TEST_CASE("QML: Devices settings pairs by network address", "[qml][settings][devices]") {
    const auto settingsDialogQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    const auto devicesPageQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DevicesSettingsPage.qml"));
    REQUIRE(!settingsDialogQml.isEmpty());
    REQUIRE(!devicesPageQml.isEmpty());

    REQUIRE(devicesPageQml.contains(QStringLiteral("objectName: \"pairByAddressButton\"")));
    REQUIRE(devicesPageQml.contains(QStringLiteral("page.openPairByAddressDialog()")));
    REQUIRE(settingsDialogQml.count(QStringLiteral("openPairByAddressDialog: root.openPairByAddressDialog")) == 2);
    REQUIRE(settingsDialogQml.contains(QStringLiteral("id: pairByAddressDialog")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("root.startConnectProbe(\"\", \"\", host, port, \"pair\")")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("syncController.requestDevicePairingByHost(host, port)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("function onPairingHostResolved(host, port, deviceId, deviceName)")));
    REQUIRE(settingsDialogQml.contains(QStringLiteral("DataStore.setPairedDevicePreferredEndpoint(deviceId, pending.host, pending.port)")));
}

TEST_CASE("QML: Settings dialog text field placeholders follow the theme", "[qml][settings][devices]") {
    const auto settingsDialogQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    REQUIRE(!settingsDialogQml.isEmpty());

    const auto placeholders = settingsDialogQml.count(QStringLiteral("placeholderText: qsTr("));
    REQUIRE(placeholders > 0);
    REQUIRE(settingsDialogQml.count(QStringLiteral("placeholderTextColor: ThemeManager.textMuted")) == placeholders);
}
