import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Dialog {
    id: root

    property var externalSyncController: null
    readonly property var syncController: externalSyncController
    property string pendingDeviceId: ""
    property string pendingDeviceName: ""
    property string pendingHost: ""
    property int pendingPort: 0
    property string statusMessage: ""

    signal devicePaired(string deviceId)

    title: qsTr("Pair from Available Devices")
    anchors.centerIn: parent
    modal: true
    standardButtons: Dialog.Close

    property bool isMobile: Qt.platform.os === "android" || parent.width < 600
    width: isMobile ? parent.width * 0.95 : Math.min(500, parent.width * 0.9)
    height: isMobile ? parent.height * 0.82 : Math.min(560, parent.height * 0.86)

    function refreshDevices() {
        devices.clear()
        if (!syncController || !syncController.discoveredPeers) return

        const paired = DataStore ? DataStore.getPairedDevices() : []
        const pairedIds = paired.reduce(function(result, device) {
            if (device && device.deviceId) result[device.deviceId] = true
            return result
        }, {})

        syncController.discoveredPeers.forEach(function(device) {
            if (!device || !device.deviceId || !device.host || !device.port) return
            if (pairedIds[device.deviceId]) return
            // Blocked devices stay listed: pairing with one unblocks it (requestDevicePairing).
            devices.append({
                deviceId: device.deviceId,
                blocked: !!DataStore && DataStore.isDeviceUnpaired(device.deviceId),
                deviceName: device.deviceName || "",
                userName: device.userName || qsTr("Unknown user"),
                host: device.host,
                port: device.port
            })
        })
    }

    function requestPairing(deviceId, deviceName, host, port) {
        if (!syncController || !syncController.requestDevicePairing) return
        if (!syncController.requestDevicePairing(deviceId, host, port)) return
        pendingDeviceId = deviceId
        pendingDeviceName = deviceName
        pendingHost = host
        pendingPort = port
        statusMessage = qsTr("Pairing request sent")
    }

    function handleResponse(deviceId, accepted, reason, workspaceId) {
        if (deviceId !== pendingDeviceId) return
        if (!accepted) {
            statusMessage = reason && reason !== ""
                ? reason
                : qsTr("The request was not accepted")
            pendingDeviceId = ""
            return
        }

        // A device without a workspace joins the one the peer accepted it into.
        const workspace = syncController && syncController.workspaceId !== "" ? syncController.workspaceId : workspaceId
        DataStore.savePairedDevice(
            deviceId,
            pendingDeviceName !== "" ? pendingDeviceName : "Paired device", // stored device name; not translated
            workspace)
        DataStore.updatePairedDeviceEndpoint(deviceId, pendingHost, pendingPort)
        statusMessage = qsTr("Device paired")
        pendingDeviceId = ""
        root.devicePaired(deviceId)
        refreshDevices()
    }

    onOpened: {
        pendingDeviceId = ""
        pendingDeviceName = ""
        pendingHost = ""
        pendingPort = 0
        statusMessage = ""
        refreshDevices()
    }

    ListModel {
        id: devices
        objectName: "pairingDevices"
    }

    Connections {
        target: root.syncController
        enabled: root.syncController !== null

        function onDiscoveredPeersChanged() {
            root.refreshDevices()
        }

        function onPairingResponseReceived(deviceId, accepted, reason, workspaceId) {
            root.handleResponse(deviceId, accepted, reason, workspaceId)
        }

        function onBlockedByPeer(deviceId, deviceName) {
            if (deviceId !== root.pendingDeviceId) return
            const label = root.pendingDeviceName !== "" ? root.pendingDeviceName : deviceId
            //: %1 is the other device's name
            root.statusMessage = qsTr("%1 has blocked this device. Unblock it in Settings → Devices on %1, then try again.")
                .arg(label)
            root.pendingDeviceId = ""
        }

        function onError(message) {
            if (root.visible) root.statusMessage = message
        }
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: root.isMobile ? 0 : 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusSmall
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingSmall

        Text {
            Layout.fillWidth: true
            visible: devices.count === 0
            text: qsTr("No available devices found")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: devices

            delegate: Item {
                required property string deviceId
                required property string deviceName
                required property string userName
                required property string host
                required property int port
                required property bool blocked

                width: ListView.view.width
                height: 72

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: ThemeManager.spacingSmall
                    anchors.rightMargin: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            text: userName
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: deviceName || qsTr("Unknown device")
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: blocked
                                  //: %1 is host:port
                                  ? qsTr("Blocked · pairing unblocks it · %1").arg(host + ":" + port)
                                  : host + ":" + port
                            color: blocked ? ThemeManager.danger : ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                        }
                    }

                    Button {
                        text: qsTr("Pair")
                        enabled: root.pendingDeviceId === ""
                        onClicked: root.requestPairing(
                            deviceId, deviceName, host, port)
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: ThemeManager.border
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.statusMessage !== ""
            text: root.statusMessage
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }
}
