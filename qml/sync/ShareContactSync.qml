import QtQuick
import Zinc 1.0

Item {
    id: root
    visible: false
    width: 0
    height: 0

    property var contact: ({})
    property bool applyingIncoming: false
    property bool configured: false

    readonly property string contactId: contact && contact.contactId ? contact.contactId : ""
    readonly property string channelId: contact && contact.shareChannelId ? contact.shareChannelId : ""

    function start() {
        if (contactId === "" || channelId === "") return
        if (!controller.configured || controller.workspaceId !== channelId) {
            if (!controller.configureDirectShare(channelId, DataStore.currentUserName())) return
        }
        configured = controller.startSync()
        connectToStoredEndpoint()
    }

    function connectToStoredEndpoint() {
        if (!configured || !contact || !contact.host || !contact.port) return
        controller.connectToPeer(contactId, contact.host, contact.port)
    }

    function sendPages() {
        if (applyingIncoming || !configured || !controller.syncing || controller.peerCount <= 0) return
        const pages = DataStore.getSharePagesForContact(contactId)
        const revocations = DataStore.getPendingShareRevocations(contactId)
        if ((!pages || pages.length === 0) && (!revocations || revocations.length === 0)) return
        controller.sendPageSnapshot(JSON.stringify({
            kind: "directSharePages",
            shareChannelId: channelId,
            sharedPages: pages,
            revokedSourcePageIds: revocations
        }))
    }

    function applyPayload(jsonPayload) {
        let payload
        try {
            payload = JSON.parse(jsonPayload)
        } catch (error) {
            return
        }
        if (!payload || payload.kind !== "directSharePages" || payload.shareChannelId !== channelId) return
        applyingIncoming = true
        DataStore.applyIncomingSharedPages(contactId, payload.sharedPages || [])
        DataStore.freezeIncomingSharedPages(contactId, payload.revokedSourcePageIds || [])
        applyingIncoming = false
    }

    SyncController {
        id: controller

        onPeerDiscovered: function(deviceId, deviceName, scopeId, host, port) {
            if (deviceId === root.contactId && scopeId === root.channelId) {
                controller.connectToPeer(deviceId, host, port)
            }
        }
        onPeerApprovalRequired: function(deviceId) {
            if (deviceId === root.contactId) controller.approvePeer(deviceId, true)
        }
        onPeerHelloReceived: function(deviceId, deviceName, scopeId, host, port) {
            if (deviceId !== root.contactId || scopeId !== root.channelId) return
            DataStore.saveSharedContact(deviceId, root.contact.displayName || deviceName,
                                        deviceName, root.channelId, host, port)
        }
        onPeerConnected: root.sendPages()
        onPageSnapshotReceived: function(jsonPayload) { root.applyPayload(jsonPayload) }
    }

    Timer {
        id: sendTimer
        interval: 250
        repeat: false
        onTriggered: root.sendPages()
    }

    Connections {
        target: DataStore

        function onPagesChanged() {
            if (!root.applyingIncoming) sendTimer.restart()
        }
        function onPageContentChanged() {
            if (!root.applyingIncoming) sendTimer.restart()
        }
    }

    Component.onCompleted: start()
    onContactChanged: start()
}
