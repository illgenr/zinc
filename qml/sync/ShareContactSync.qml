import QtQuick
import Zinc 1.0

Item {
    id: root
    visible: false
    width: 0
    height: 0

    property var contact: ({})
    property var syncController: null
    property bool applyingIncoming: false
    property bool debugSyncUi: false
    // Hash of the picture already sent on this connection; null forces the next payload to include it.
    property var sentAvatarHash: null

    readonly property string contactId: contact && contact.contactId ? contact.contactId : ""
    readonly property string channelId: contact && contact.shareChannelId ? contact.shareChannelId : ""

    function connectToStoredEndpoint() {
        if (!syncController || contactId === "" || channelId === "") return
        if (!contact || !contact.host || !contact.port) return
        syncController.connectDirectSharePeer(contactId, contact.host, contact.port)
        if (syncController.isPeerConnected(contactId)) sendPages()
    }

    function senderProfile() {
        const profile = DataStore.currentUserProfile()
        const result = { color: profile.color, avatarHash: profile.avatarHash }
        if (profile.avatarHash !== sentAvatarHash) result.avatar = profile.avatar
        return result
    }

    function sendPages() {
        if (applyingIncoming || !syncController || contactId === "" || channelId === "") return
        const pages = DataStore.getSharePagesForContact(contactId)
        const revocations = DataStore.getPendingShareRevocations(contactId)
        const connected = syncController.isPeerConnected
            ? syncController.isPeerConnected(contactId) : false
        if (debugSyncUi) {
            console.log("SHARESYNC: send evaluation contactId=", contactId,
                        "pages=", pages ? pages.length : 0,
                        "revocations=", revocations ? revocations.length : 0,
                        "connected=", connected)
        }
        if ((!pages || pages.length === 0) && (!revocations || revocations.length === 0)) return
        if (revocations && revocations.length > 0) {
            console.log("SHARESYNC: sending revocations contactId=", contactId,
                        "sourcePageIds=", JSON.stringify(revocations))
        }
        const profile = senderProfile()
        const sent = syncController.sendDirectSharePayload(
            contactId,
            channelId,
            JSON.stringify({
                kind: "directSharePages",
                sharedPages: pages,
                revokedSourcePageIds: revocations,
                senderProfile: profile
            }))
        if (sent) sentAvatarHash = profile.avatarHash
        if (debugSyncUi) console.log("SHARESYNC: send result contactId=", contactId, "sent=", sent)
    }

    function applyPayload(jsonPayload) {
        let payload
        try {
            payload = JSON.parse(jsonPayload)
        } catch (error) {
            return
        }
        if (!payload || payload.kind !== "directSharePages" ||
                payload.shareChannelId !== channelId) return
        console.log("SHARESYNC: receiving pages contactId=", contactId,
                    "pages=", payload.sharedPages ? payload.sharedPages.length : 0,
                    "revocations=", payload.revokedSourcePageIds
                        ? payload.revokedSourcePageIds.length : 0)
        applyingIncoming = true
        if (payload.senderProfile) DataStore.applySharedUserProfile(contactId, payload.senderProfile)
        DataStore.applyIncomingSharedPages(contactId, payload.sharedPages || [])
        const revocations = payload.revokedSourcePageIds || []
        if (revocations.length > 0) {
            console.log("SHARESYNC: receiving revocations contactId=", contactId,
                        "sourcePageIds=", JSON.stringify(revocations))
        }
        DataStore.revokeIncomingSharedPages(contactId, revocations)
        applyingIncoming = false
    }

    Connections {
        target: root.syncController
        enabled: root.syncController !== null

        function onPeerDiscovered(deviceId, deviceName, host, port) {
            if (deviceId === root.contactId) {
                root.syncController.connectDirectSharePeer(deviceId, host, port)
            }
        }

        function onPeerHelloReceived(deviceId, deviceName, host, port) {
            if (deviceId !== root.contactId) return
            root.sendPages()
            DataStore.saveSharedContact(
                deviceId, root.contact.displayName || deviceName,
                deviceName, root.channelId, host, port)
        }

        function onPeerConnected(deviceId) {
            if (deviceId !== root.contactId) return
            root.sentAvatarHash = null
            root.sendPages()
        }

        function onPeerDisconnected(deviceId) {
            if (deviceId === root.contactId) root.sentAvatarHash = null
        }

        function onDirectSharePayloadReceived(deviceId, shareChannelId, jsonPayload) {
            if (deviceId !== root.contactId || shareChannelId !== root.channelId) return
            root.applyPayload(jsonPayload)
        }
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

        // A merge of the peer's edit with ours is newer than both; send it back once the incoming
        // batch is applied (sendPages is skipped while it is) so the peer adopts it too.
        function onPagesAutoMerged() {
            sendTimer.restart()
        }

        function onCurrentUserProfileChanged() {
            sendTimer.restart()
        }

        function onSharedContactRevocationReady(removedContactId) {
            if (removedContactId === root.contactId) root.sendPages()
        }
    }

    Component.onCompleted: connectToStoredEndpoint()
    onContactChanged: {
        sentAvatarHash = null
        connectToStoredEndpoint()
    }
}
