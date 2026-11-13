import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

ThemedDialog {
    id: root

    property var syncController: null
    property string pendingDeviceId: ""
    property string pendingChannelId: ""
    property string statusMessage: ""

    signal userPaired(string contactId)

    title: qsTr("Pair Shared User")
    anchors.centerIn: parent
    modal: true
    standardButtons: Dialog.Close

    property bool isMobile: PlatformInfo.os === "android" || parent.width < 600
    width: isMobile ? parent.width * 0.95 : Math.min(480, parent.width * 0.9)
    height: isMobile ? parent.height * 0.82 : Math.min(560, parent.height * 0.86)

    function refreshDevices() {
        devices.clear()
        if (!syncController || !syncController.discoveredPeers) return

        syncController.discoveredPeers.forEach(function(device) {
            if (!device || !device.deviceId || !device.host || !device.port) return
            if (DataStore && DataStore.isDeviceUnpaired(device.deviceId)) return
            devices.append({
                deviceId: device.deviceId,
                deviceName: device.deviceName || "",
                userName: device.userName || qsTr("Unknown user"),
                host: device.host,
                port: device.port
            })
        })
    }

    function requestPairing(deviceId, host, port) {
        if (!syncController || !syncController.requestDirectShare) return
        const channelId = syncController.requestDirectShare(
            deviceId, host, port, DataStore.currentUserName())
        if (!channelId || channelId === "") return
        pendingDeviceId = deviceId
        pendingChannelId = channelId
        statusMessage = qsTr("Share request sent")
    }

    function handleResponse(deviceId, deviceName, userName, accepted, blocked,
                            reason, shareChannelId, host, port) {
        if (deviceId !== pendingDeviceId || shareChannelId !== pendingChannelId) return
        if (!accepted) {
            statusMessage = blocked
                ? qsTr("This user blocked the request")
                : (reason && reason !== "" ? reason : qsTr("The request was not accepted"))
            pendingDeviceId = ""
            pendingChannelId = ""
            return
        }

        const displayName = userName && userName !== "" ? userName : deviceName
        DataStore.saveSharedContact(
            deviceId, displayName, deviceName, shareChannelId, host, port)
        pendingDeviceId = ""
        pendingChannelId = ""
        statusMessage = qsTr("Shared user paired")
        root.userPaired(deviceId)
        refreshDevices()
    }

    onOpened: {
        pendingDeviceId = ""
        pendingChannelId = ""
        statusMessage = ""
        refreshDevices()
    }

    ListModel {
        id: devices
    }

    Connections {
        target: root.syncController
        enabled: root.syncController !== null

        function onDiscoveredPeersChanged() {
            root.refreshDevices()
        }

        function onDirectShareResponseReceived(deviceId, deviceName, userName,
                                               accepted, blocked, reason,
                                               shareChannelId, host, port) {
            root.handleResponse(deviceId, deviceName, userName, accepted, blocked,
                                reason, shareChannelId, host, port)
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
            spacing: 0

            delegate: Item {
                required property string deviceId
                required property string deviceName
                required property string userName
                required property string host
                required property int port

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
                            text: host + ":" + port
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                        }
                    }

                    Button {
                        text: qsTr("Pair")
                        enabled: root.pendingDeviceId === "" &&
                                 DataStore.currentUserName().trim().length > 0
                        onClicked: root.requestPairing(deviceId, host, port)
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
