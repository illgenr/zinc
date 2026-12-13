import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "../sync/PairingLogic.js" as PairingLogic

ThemedDialog {
    id: root

    property var syncController: null
    property string pendingDeviceId: ""
    property string pendingChannelId: ""
    // Set when the request went to a typed address; kept as the contact's endpoint.
    property string pendingHost: ""
    property int pendingPort: 0
    property string statusMessage: ""
    property string addressHostText: ""
    property string addressPortText: ""
    readonly property string addressHost: addressHostText.trim()
    readonly property int addressPort: PairingLogic.parsePort(addressPortText)
    readonly property bool canRequest: pendingChannelId === "" &&
                                       DataStore.currentUserName().trim().length > 0

    signal userPaired(string contactId)

    title: qsTr("Add Share Contact")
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
        pendingHost = ""
        pendingPort = 0
        statusMessage = qsTr("Share request sent")
    }

    // For a user whose device discovery cannot see: another network, a Tailscale name, an IP.
    function requestPairingByAddress() {
        if (!syncController || !syncController.requestDirectShareByHost || addressHost === "") return
        if (addressPort <= 0) {
            statusMessage = qsTr("Invalid port")
            return
        }
        const channelId = syncController.requestDirectShareByHost(
            addressHost, addressPort, DataStore.currentUserName())
        if (!channelId || channelId === "") return
        pendingDeviceId = ""
        pendingChannelId = channelId
        pendingHost = addressHost
        pendingPort = addressPort
        statusMessage = qsTr("Share request sent. Waiting for %1 to accept.").arg(addressHost)
    }

    function clearPending() {
        pendingDeviceId = ""
        pendingChannelId = ""
        pendingHost = ""
        pendingPort = 0
    }

    function handleResponse(deviceId, deviceName, userName, accepted, blocked,
                            reason, shareChannelId, host, port) {
        const pending = { deviceId: pendingDeviceId, channelId: pendingChannelId,
                          host: pendingHost, port: pendingPort }
        if (!PairingLogic.shareResponseMatches(pending, deviceId, shareChannelId)) return
        if (!accepted) {
            statusMessage = blocked
                ? qsTr("This user blocked the request")
                : (reason && reason !== "" ? reason : qsTr("The request was not accepted"))
            clearPending()
            return
        }

        const displayName = userName && userName !== "" ? userName : deviceName
        const endpoint = PairingLogic.sharedContactEndpoint(pending, host, port)
        DataStore.saveSharedContact(
            deviceId, displayName, deviceName, shareChannelId, endpoint.host, endpoint.port)
        clearPending()
        statusMessage = qsTr("Share contact added")
        root.userPaired(deviceId)
        refreshDevices()
    }

    onOpened: {
        clearPending()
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
            text: qsTr("Connect to share individual pages or notebooks only. This does not sync your full workspace.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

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
                        text: qsTr("Request")
                        enabled: root.canRequest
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

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: ThemeManager.border
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Or enter the address of the other user's device, such as a Tailscale name (server.tail1234.ts.net), a local name (server.local), or an IP address. Zinc must be running there with sync turned on.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            TextField {
                id: addressHostField
                objectName: "sharedUserAddressHostField"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                placeholderText: qsTr("Hostname or IP address")
                placeholderTextColor: ThemeManager.textMuted
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                text: root.addressHostText
                onTextChanged: root.addressHostText = text
                onAccepted: if (addressPairButton.enabled) root.requestPairingByAddress()
            }

            TextField {
                objectName: "sharedUserAddressPortField"
                Layout.preferredWidth: 96
                //: %1 is the default sync port number
                placeholderText: qsTr("Port (%1)").arg(PairingLogic.defaultSyncPort)
                placeholderTextColor: ThemeManager.textMuted
                inputMethodHints: Qt.ImhDigitsOnly
                text: root.addressPortText
                onTextChanged: root.addressPortText = text
                onAccepted: if (addressPairButton.enabled) root.requestPairingByAddress()
            }

            Button {
                id: addressPairButton
                objectName: "sharedUserAddressPairButton"
                text: qsTr("Request")
                enabled: root.canRequest && root.addressHost !== ""
                onClicked: root.requestPairingByAddress()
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
