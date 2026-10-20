import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "../../components/Placeholders.js" as Placeholders

SettingsPage {
    id: page
    enabled: DataStore && DataStore.schemaVersion >= 0

    signal pairDevice()

    property var syncController: null
    property var pairedDevicesModel: null
    property var availableDevicesModel: null
    property var refreshPairedDevices: null
    property var refreshAvailableDevices: null
    property var openEndpointEditor: null
    property var openRenameDeviceDialog: null
    property var connectToPeer: null
    property string pendingDeviceName: ""
    property string statusMessage: ""
    property var unpairedDevices: []
    property var sharedUserDevices: []

    function refreshUnpairedDevices() {
        page.unpairedDevices = DataStore ? DataStore.getUnpairedDevices() : []
    }

    function refreshSharedUserDevices() {
        page.sharedUserDevices = DataStore ? DataStore.getSharedUsers() : []
    }

    // Unpair through the sync controller so the peer is notified and the
    // device lands on the persisted blocklist; fall back to plain removal.
    function unpairDevice(deviceId) {
        if (page.syncController && page.syncController.unpairDevice) {
            page.syncController.unpairDevice(deviceId)
        } else if (DataStore) {
            DataStore.removePairedDevice(deviceId)
        }
    }

    function unpairAllDevices() {
        if (!DataStore) return
        const devices = DataStore.getPairedDevices()
        for (let i = 0; i < devices.length; ++i) {
            page.unpairDevice(devices[i].deviceId)
        }
    }

    function focusFirstControl() {
        if (!pairNewDeviceButton || !pairNewDeviceButton.visible || !pairNewDeviceButton.enabled) {
            console.log("DevicesSettingsPage focus: pairNewDeviceButton unavailable visible=",
                        pairNewDeviceButton ? pairNewDeviceButton.visible : "n/a",
                        "enabled=", pairNewDeviceButton ? pairNewDeviceButton.enabled : "n/a")
            return false
        }
        console.log("DevicesSettingsPage focus: focusing pairNewDeviceButton")
        pairNewDeviceButton.forceActiveFocus()
        return true
    }

    function isOnline(lastSeen) {
        if (!lastSeen || lastSeen === "") return false
        const iso = lastSeen.indexOf("T") >= 0 ? lastSeen : lastSeen.replace(" ", "T") + "Z"
        const t = Date.parse(iso)
        if (isNaN(t)) return false
        return (Date.now() - t) < 15000
    }

    function resolvedDeviceName(deviceId, discoveredName, pairedName) {
        if (pairedName && pairedName !== "") return Placeholders.deviceName(pairedName)
        if (discoveredName && discoveredName !== "") return Placeholders.deviceName(discoveredName)
        return deviceId
    }

    function syncFromController() {
        pendingDeviceName = page.syncController ? page.syncController.deviceName : ""
    }

    function saveIdentity() {
        if (!page.syncController || !page.syncController.saveIdentity) {
            statusMessage = qsTr("Sync controller unavailable")
            return
        }
        if (!page.syncController.saveIdentity(page.syncController.workspaceName, pendingDeviceName)) {
            statusMessage = qsTr("Failed to save device name")
            return
        }
        page.syncFromController()
        statusMessage = page.syncController.syncing
                ? qsTr("Device name saved and sync restarted.")
                : qsTr("Device name saved.")
    }

    Component.onCompleted: {
        page.syncFromController()
        if (page.refreshPairedDevices) page.refreshPairedDevices()
        if (page.refreshAvailableDevices) page.refreshAvailableDevices()
        page.refreshUnpairedDevices()
        page.refreshSharedUserDevices()
        if (DataStore) {
            DataStore.unpairedDevicesChanged.connect(page.refreshUnpairedDevices)
            DataStore.sharedUsersChanged.connect(page.refreshSharedUserDevices)
        }
    }

    Component.onDestruction: {
        if (DataStore) {
            DataStore.unpairedDevicesChanged.disconnect(page.refreshUnpairedDevices)
            DataStore.sharedUsersChanged.disconnect(page.refreshSharedUserDevices)
        }
    }

    onVisibleChanged: {
        if (!visible) return
        page.syncFromController()
        page.statusMessage = ""
        if (page.refreshPairedDevices) page.refreshPairedDevices()
        if (page.refreshAvailableDevices) page.refreshAvailableDevices()
        page.refreshUnpairedDevices()
        page.refreshSharedUserDevices()
    }

    SettingsSection {
        title: qsTr("This Device")

        SettingsRow {
            label: qsTr("This device name")

            TextField {
                id: deviceNameField
                Layout.fillWidth: true
                text: page.pendingDeviceName
                placeholderText: qsTr("This Device")
                onTextChanged: page.pendingDeviceName = text
                onAccepted: page.saveIdentity()
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            SettingsButton {
                text: qsTr("Save Name")
                enabled: page.pendingDeviceName.trim().length > 0
                onClicked: page.saveIdentity()
            }

            Text {
                visible: page.statusMessage !== ""
                text: page.statusMessage
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    SettingsSection {
        title: qsTr("Available Devices")

        Text {
            text: qsTr("No devices discovered")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            visible: page.availableDevicesModel && page.availableDevicesModel.count === 0
        }

        Repeater {
            model: page.availableDevicesModel

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                implicitHeight: deviceRow.implicitHeight + ThemeManager.spacingSmall * 2
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surfaceHover
                border.width: 1
                border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border

                RowLayout {
                    id: deviceRow
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        clip: true

                        Text {
                            text: page.resolvedDeviceName(deviceId, deviceName, pairedDeviceName)
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            Layout.fillWidth: true
                        }

                        Text {
                            Layout.fillWidth: true
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            text: (host && host !== "" && port && port > 0) ? (host + ":" + port) : qsTr("unknown")
                        }
                    }

                    SettingsButton {
                        text: qsTr("Endpoint…")
                        enabled: DataStore && deviceId && deviceId !== ""
                        Layout.preferredHeight: 28
                        Layout.preferredWidth: 92
                        Layout.minimumWidth: 92

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                            border.width: 1
                            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
                        }

                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeSmall
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }

                        onClicked: {
                            if (page.openEndpointEditor) {
                                page.openEndpointEditor(deviceId, page.resolvedDeviceName(deviceId, deviceName, pairedDeviceName),
                                                        host && host !== "" ? host : "",
                                                        port && port > 0 ? ("" + port) : "")
                            }
                        }
                    }

                    SettingsButton {
                        text: pairedDeviceName && pairedDeviceName !== "" ? qsTr("Connect") : qsTr("Pair")
                        enabled: page.syncController && page.syncController.syncing &&
                                 deviceId && deviceId !== "" &&
                                 host && host !== "" && port && port > 0
                        Layout.preferredHeight: 28
                        Layout.preferredWidth: 80
                        Layout.minimumWidth: 80

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.accentHover : ThemeManager.accent
                        }

                        contentItem: Text {
                            text: parent.text
                            color: "white"
                            font.pixelSize: ThemeManager.fontSizeSmall
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }

                        onClicked: {
                            console.log("SettingsDialog: connect to discovered peer", deviceId, host, port)
                            if (page.connectToPeer) page.connectToPeer(
                                        deviceId,
                                        page.resolvedDeviceName(deviceId, deviceName, pairedDeviceName),
                                        host,
                                        port)
                        }
                    }
                }
            }
        }
    }

    SettingsSection {
        title: qsTr("Paired Devices")

        Text {
            text: qsTr("No devices paired")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            visible: page.pairedDevicesModel && page.pairedDevicesModel.count === 0
        }

        Repeater {
            model: page.pairedDevicesModel

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                implicitHeight: deviceRow.implicitHeight + ThemeManager.spacingSmall * 2
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surfaceHover
                border.width: 1
                border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border

                RowLayout {
                    id: deviceRow
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        clip: true

                        Text {
                            text: Placeholders.deviceName(deviceName)
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            Layout.fillWidth: true
                        }

                        Text {
                            text: workspaceId
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            Layout.fillWidth: true
                        }

                        Text {
                            Layout.fillWidth: true
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            text: {
                                const online = page.isOnline(lastSeen)
                                const endpoint = (host && host !== "" && port && port > 0) ? (host + ":" + port) : qsTr("unknown")
                                //: %1 is host:port, or "unknown"
                                return online ? qsTr("Available (%1)").arg(endpoint) : qsTr("Offline (%1)").arg(endpoint)
                            }
                        }
                    }

                    Item {
                        Layout.preferredWidth: 172
                        Layout.minimumWidth: 172
                        Layout.alignment: Qt.AlignVCenter
                        implicitHeight: actionFlow.implicitHeight

                        Flow {
                            id: actionFlow
                            width: parent.width
                            spacing: ThemeManager.spacingSmall
                            layoutDirection: Qt.LeftToRight
                            flow: Flow.LeftToRight

                            SettingsButton {
                                text: qsTr("Rename…")
                                width: 84
                                height: 28

                                background: Rectangle {
                                    radius: ThemeManager.radiusSmall
                                    color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                                    border.width: 1
                                    border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
                                }

                                contentItem: Text {
                                    text: parent.text
                                    color: ThemeManager.text
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }

                                onClicked: {
                                    if (page.openRenameDeviceDialog) {
                                        page.openRenameDeviceDialog(deviceId, deviceName)
                                    }
                                }
                            }

                            SettingsButton {
                                text: qsTr("Remove")
                                width: 80
                                height: 28

                                background: Rectangle {
                                    radius: ThemeManager.radiusSmall
                                    color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                                    border.width: 1
                                    border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
                                }

                                contentItem: Text {
                                    text: parent.text
                                    color: ThemeManager.text
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }

                                onClicked: page.unpairDevice(deviceId)
                            }
                        }
                    }
                }
            }
        }

        SettingsButton {
            Layout.fillWidth: true
            text: qsTr("Remove All Devices")
            visible: page.pairedDevicesModel && page.pairedDevicesModel.count > 0

            background: Rectangle {
                implicitHeight: 44
                radius: ThemeManager.radiusSmall
                color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                border.width: 1
                border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
            }

            contentItem: Text {
                text: parent.text
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            onClicked: page.unpairAllDevices()
        }

        SettingsButton {
            id: pairNewDeviceButton
            Layout.fillWidth: true
            text: qsTr("Pair from Available Devices")

            background: Rectangle {
                implicitHeight: 44
                radius: ThemeManager.radiusSmall
                color: parent.pressed ? ThemeManager.accentHover : ThemeManager.accent
            }

            contentItem: Text {
                text: parent.text
                color: "white"
                font.pixelSize: ThemeManager.fontSizeNormal
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            onClicked: page.pairDevice()
        }
    }

    SettingsSection {
        title: qsTr("Shared User Devices")

        Text {
            text: qsTr("No shared user devices paired")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            visible: page.sharedUserDevices.length === 0
        }

        Repeater {
            model: page.sharedUserDevices

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                implicitHeight: sharedUserDeviceRow.implicitHeight + ThemeManager.spacingSmall * 2
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surfaceHover
                border.width: 1
                border.color: ThemeManager.border

                Flow {
                    id: sharedUserDeviceRow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    Text {
                        id: sharedUserDeviceIcon
                        objectName: "sharedUserDeviceIcon"
                        text: "\u2194"
                        color: ThemeManager.accent
                        font.pixelSize: 20
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        width: 28
                        height: 28

                        HoverHandler {
                            id: sharedUserDeviceIconHover
                        }

                        ToolTip.visible: sharedUserDeviceIconHover.hovered
                        ToolTip.text: qsTr("Shared user device")
                    }

                    ColumnLayout {
                        width: Math.max(
                                   120,
                                   sharedUserDeviceRow.width - 28 - 80 -
                                   ThemeManager.spacingSmall * 2)
                        spacing: 2
                        clip: true

                        Text {
                            Layout.fillWidth: true
                            text: modelData.displayName && modelData.displayName !== ""
                                  ? modelData.displayName : qsTr("Unknown user")
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                        }

                        Text {
                            Layout.fillWidth: true
                            text: modelData.deviceName && modelData.deviceName !== ""
                                  ? Placeholders.deviceName(modelData.deviceName) : modelData.contactId
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                        }

                        Text {
                            Layout.fillWidth: true
                            text: modelData.host && modelData.host !== "" &&
                                  modelData.port && modelData.port > 0
                                  ? modelData.host + ":" + modelData.port
                                  : qsTr("unknown endpoint")
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                        }
                    }

                    SettingsButton {
                        text: qsTr("Remove")
                        width: 80
                        height: 28

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                            border.width: 1
                            border.color: (parent && parent.visualFocus)
                                          ? ThemeManager.accent : ThemeManager.border
                        }

                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeSmall
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }

                        onClicked: DataStore.removeSharedContact(modelData.contactId)
                    }
                }
            }
        }
    }

    SettingsSection {
        title: qsTr("Blocked Devices")
        visible: page.unpairedDevices.length > 0

        Text {
            Layout.fillWidth: true
            text: qsTr("Unpaired devices that cannot reconnect until paired again.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        Repeater {
            model: page.unpairedDevices

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                implicitHeight: blockedRow.implicitHeight + ThemeManager.spacingSmall * 2
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surfaceHover
                border.width: 1
                border.color: ThemeManager.border

                RowLayout {
                    id: blockedRow
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        clip: true

                        Text {
                            text: modelData.deviceName && modelData.deviceName !== ""
                                  ? Placeholders.deviceName(modelData.deviceName) : modelData.deviceId
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            Layout.fillWidth: true
                        }

                        Text {
                            Layout.fillWidth: true
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                            wrapMode: Text.NoWrap
                            maximumLineCount: 1
                            text: modelData.lastHost && modelData.lastHost !== ""
                                  ? modelData.lastHost : qsTr("unknown host")
                        }
                    }

                    SettingsButton {
                        text: qsTr("Unblock")
                        Layout.preferredHeight: 28
                        Layout.preferredWidth: 84
                        Layout.minimumWidth: 84

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                            border.width: 1
                            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
                        }

                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeSmall
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }

                        onClicked: DataStore.removeUnpairedDevice(modelData.deviceId)
                    }
                }
            }
        }
    }
}
