import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "../../components/Placeholders.js" as Placeholders

SettingsPage {
    id: page
    enabled: DataStore && DataStore.schemaVersion >= 0

    signal pairDevice()
    signal addShareContact()

    property var syncController: null
    property var pairedDevicesModel: null
    property var availableDevicesModel: null
    property var refreshPairedDevices: null
    property var refreshAvailableDevices: null
    property var openEndpointEditor: null
    property var openRenameDeviceDialog: null
    property var openPairByAddressDialog: null
    property var connectToPeer: null
    property string pendingDeviceName: ""
    property string statusMessage: ""
    property var unpairedDevices: []
    readonly property var blockedDeviceIds: page.unpairedDevices.reduce(function(ids, device) {
        if (device && device.deviceId) ids[device.deviceId] = true
        return ids
    }, {})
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
        if (syncEnabledSwitch && syncEnabledSwitch.visible && syncEnabledSwitch.enabled) {
            syncEnabledSwitch.forceActiveFocus()
            return true
        }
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

    // Reads peerCount so bindings re-evaluate as peers connect and disconnect.
    function peerConnected(deviceId) {
        if (!page.syncController || !deviceId || page.syncController.peerCount < 0) return false
        return page.syncController.isPeerConnected(deviceId)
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
        if (!page.syncController.saveIdentity(pendingDeviceName)) {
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
        title: qsTr("Sync Settings")

        SettingsRow {
            label: qsTr("Enable sync")
            SettingsSwitch {
                id: syncEnabledSwitch
                checked: page.syncController ? page.syncController.syncEnabled : true
                enabled: page.syncController !== null
                onToggled: page.syncController.syncEnabled = checked
            }
        }

        SettingsRow {
            label: qsTr("Auto sync")

            SettingsSwitch {
                id: autoSyncSwitch
                checked: SyncPreferences.autoSyncEnabled
                onToggled: SyncPreferences.autoSyncEnabled = checked
            }
        }
    }

    SettingsSection {
        title: qsTr("This Device")

        Text {
            Layout.fillWidth: true
            text: qsTr("This device name")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            TextField {
                id: deviceNameField
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: page.pendingDeviceName
                placeholderText: qsTr("This Device")
                onTextChanged: page.pendingDeviceName = text
                onAccepted: page.saveIdentity()
            }

            DeviceActionButton {
                kind: "primary"
                text: qsTr("Save Name")
                touchSized: page.width < 520
                enabled: page.pendingDeviceName.trim().length > 0
                         && page.pendingDeviceName !== (page.syncController ? page.syncController.deviceName : "")
                onClicked: page.saveIdentity()
            }
        }

        Text {
            Layout.fillWidth: true
            visible: page.statusMessage !== ""
            text: page.statusMessage
            color: ThemeManager.success
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("Available Devices")

        Text {
            Layout.fillWidth: true
            text: qsTr("Devices on your local network. Pairing syncs your entire workspace.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        DeviceEmptyState {
            visible: page.availableDevicesModel && page.availableDevicesModel.count === 0
            text: qsTr("No devices discovered")
            hint: qsTr("Open Zinc on another device on this network and it will appear here.")
        }

        Repeater {
            model: page.availableDevicesModel

            DeviceCard {
                id: availableCard
                readonly property bool paired: !!pairedDeviceName && pairedDeviceName !== ""
                readonly property bool blocked: !!page.blockedDeviceIds[model.deviceId]
                readonly property bool hasEndpoint: !!host && host !== "" && !!port && port > 0

                deviceId: model.deviceId
                title: page.resolvedDeviceName(model.deviceId, deviceName, pairedDeviceName)
                detail: hasEndpoint ? (host + ":" + port) : qsTr("unknown")
                status: blocked ? "blocked" : page.peerConnected(model.deviceId) ? "connected" : "available"
                statusText: blocked ? qsTr("Blocked") : paired ? qsTr("Paired") : qsTr("New")

                DeviceActionButton {
                    objectName: "deviceUnblockButton"
                    visible: availableCard.blocked
                    text: qsTr("Unblock")
                    onClicked: DataStore.removeUnpairedDevice(model.deviceId)
                }

                DeviceActionButton {
                    text: qsTr("Endpoint…")
                    visible: !availableCard.blocked
                    enabled: DataStore && model.deviceId && model.deviceId !== ""
                    onClicked: {
                        if (page.openEndpointEditor) {
                            page.openEndpointEditor(model.deviceId, availableCard.title,
                                                    availableCard.hasEndpoint ? host : "",
                                                    availableCard.hasEndpoint ? ("" + port) : "")
                        }
                    }
                }

                DeviceActionButton {
                    kind: "primary"
                    text: availableCard.paired ? qsTr("Connect") : qsTr("Pair")
                    enabled: page.syncController && page.syncController.syncing &&
                             model.deviceId && model.deviceId !== "" && availableCard.hasEndpoint
                    onClicked: {
                        console.log("SettingsDialog: connect to discovered peer", model.deviceId, host, port)
                        if (page.connectToPeer) page.connectToPeer(model.deviceId, availableCard.title, host, port)
                    }
                }
            }
        }
    }

    SettingsSection {
        title: qsTr("Synced Devices")

        Text {
            Layout.fillWidth: true
            text: qsTr("Full workspace sync: all notebooks, pages, and attachments stay in sync across these devices.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        DeviceEmptyState {
            visible: page.pairedDevicesModel && page.pairedDevicesModel.count === 0
            text: qsTr("No devices paired")
            hint: qsTr("Pair a device from Available Devices to keep your notes in sync.")
        }

        Repeater {
            model: page.pairedDevicesModel

            DeviceCard {
                readonly property string endpoint: (host && host !== "" && port && port > 0)
                                                   ? (host + ":" + port) : qsTr("unknown")

                deviceId: model.deviceId
                title: Placeholders.deviceName(deviceName)
                detail: endpoint
                status: page.peerConnected(model.deviceId) ? "connected"
                      : page.isOnline(lastSeen) ? "available" : "offline"
                statusText: status === "connected" ? qsTr("Connected")
                          : status === "available" ? qsTr("Available") : qsTr("Offline")

                DeviceActionButton {
                    text: qsTr("Rename…")
                    onClicked: {
                        if (page.openRenameDeviceDialog) {
                            page.openRenameDeviceDialog(model.deviceId, deviceName)
                        }
                    }
                }

                DeviceActionButton {
                    kind: "danger"
                    text: qsTr("Remove")
                    onClicked: page.unpairDevice(model.deviceId)
                }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.topMargin: ThemeManager.spacingTiny
            columns: page.width < 460 ? 1 : 2
            columnSpacing: ThemeManager.spacingSmall
            rowSpacing: ThemeManager.spacingSmall

            DeviceActionButton {
                id: pairNewDeviceButton
                Layout.fillWidth: true
                kind: "primary"
                touchSized: true
                text: qsTr("Pair from Available Devices")
                onClicked: page.pairDevice()
            }

            DeviceActionButton {
                objectName: "pairByAddressButton"
                Layout.fillWidth: true
                touchSized: true
                text: qsTr("Pair by Address…")
                enabled: page.syncController && page.syncController.syncing
                onClicked: if (page.openPairByAddressDialog) page.openPairByAddressDialog()
            }

            DeviceActionButton {
                kind: "danger"
                touchSized: true
                Layout.fillWidth: page.width < 460
                text: qsTr("Remove All Devices")
                visible: page.pairedDevicesModel && page.pairedDevicesModel.count > 0
                onClicked: page.unpairAllDevices()
            }
        }
    }

    SettingsSection {
        title: qsTr("Share Contacts")

        Text {
            Layout.fillWidth: true
            text: qsTr("Share selected pages or notebooks only. The rest of your workspace is never synced.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        DeviceEmptyState {
            visible: page.sharedUserDevices.length === 0
            text: qsTr("No share contacts added yet")
        }

        Repeater {
            model: page.sharedUserDevices

            DeviceCard {
                deviceId: modelData.contactId
                title: modelData.displayName && modelData.displayName !== ""
                       ? modelData.displayName : qsTr("Unknown user")
                subtitle: modelData.deviceName && modelData.deviceName !== ""
                          ? Placeholders.deviceName(modelData.deviceName) : modelData.contactId
                detail: modelData.host && modelData.host !== "" && modelData.port && modelData.port > 0
                        ? modelData.host + ":" + modelData.port
                        : qsTr("unknown endpoint")
                glyph: "\u2194"
                glyphToolTip: qsTr("Share contact")
                glyphItem.objectName: "sharedUserDeviceIcon"
                glyphItem.color: ThemeManager.accent

                DeviceActionButton {
                    kind: "danger"
                    text: qsTr("Remove")
                    onClicked: DataStore.removeSharedContact(modelData.contactId)
                }
            }
        }

        Flow {
            Layout.fillWidth: true
            Layout.topMargin: ThemeManager.spacingTiny
            spacing: ThemeManager.spacingSmall

            DeviceActionButton {
                objectName: "addShareContactButton"
                kind: "primary"
                touchSized: true
                text: qsTr("Add Share Contact…")
                onClicked: page.addShareContact()
            }
        }
    }

    SettingsSection {
        title: qsTr("Blocked Devices")
        available: page.unpairedDevices.length > 0

        Text {
            Layout.fillWidth: true
            text: qsTr("Unpaired devices that cannot reconnect until paired again.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        Repeater {
            model: page.unpairedDevices

            DeviceCard {
                deviceId: modelData.deviceId
                title: modelData.deviceName && modelData.deviceName !== ""
                       ? Placeholders.deviceName(modelData.deviceName) : modelData.deviceId
                detail: modelData.lastHost && modelData.lastHost !== ""
                        ? modelData.lastHost : qsTr("unknown host")
                status: "blocked"

                DeviceActionButton {
                    objectName: "blockedDeviceUnblockButton"
                    text: qsTr("Unblock")
                    onClicked: DataStore.removeUnpairedDevice(modelData.deviceId)
                }
            }
        }
    }
}
