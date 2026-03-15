import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import Zinc 1.0
import "../components"

Dialog {
    id: root

    signal addViaHostnameRequested()

    title: "Pair Device"
    anchors.centerIn: parent
    modal: true
    closePolicy: Popup.NoAutoClose
    standardButtons: Dialog.NoButton

    property bool isMobile: Qt.platform.os === "android" || parent.width < 600
    width: isMobile ? parent.width * 0.95 : Math.min(460, parent.width * 0.9)
    height: isMobile ? parent.height * 0.88 : Math.min(620, parent.height * 0.92)

    property string mode: "select"  // select, code_show, code_enter, passphrase
    property string verificationCode: pairingController.verificationCode
    property string statusOverride: ""
    property string statusMessage: statusOverride !== "" ? statusOverride : pairingController.status
    property string workspaceId: ""
    property string joinWorkspaceName: ""
    property string deviceName: "Zinc Device"
    property string pairingWorkspaceName: ""
    property string workspaceProposalName: ""
    property string peerWorkspaceProposalName: ""
    property string peerDeviceName: ""
    property string initialWorkspaceSuggestion: ""
    property string previousWorkspaceName: ""
    property string previousDeviceName: ""
    property bool awaitingWorkspaceChoice: false
    property bool previousSyncingState: false
    property bool pairingSucceeded: false
    property bool workspaceDecisionLocked: false
    property bool suppressOutgoingSnapshots: false
    property var pairingConnectAttempts: ({})
    property SyncController externalSyncController: null
    readonly property SyncController activeSyncController: externalSyncController ? externalSyncController : internalSyncController
    property string pagesCursorAt: ""
    property string pagesCursorId: ""
    property string deletedPagesCursorAt: ""
    property string deletedPagesCursorId: ""
    property string notebooksCursorAt: ""
    property string notebooksCursorId: ""
    property string deletedNotebooksCursorAt: ""
    property string deletedNotebooksCursorId: ""
    property string attachmentsCursorAt: ""
    property string attachmentsCursorId: ""
    property int maxSnapshotPayloadBytes: 512 * 1024

    function logPairing(eventName, details) {
        console.log("PAIRUI:", eventName, details ? JSON.stringify(details) : "")
    }

    function isPairingModeActive() {
        return mode === "code_show" || mode === "code_enter" || mode === "passphrase"
    }

    function isLocalDecisionMaker() {
        return mode === "code_show" || mode === "passphrase"
    }

    function hasWorkspaceConflict() {
        const localValue = trimText(workspaceProposalName)
        const peerValue = trimText(peerWorkspaceProposalName)
        return localValue !== "" && peerValue !== "" && localValue !== peerValue
    }

    function allowPairingBootstrap() {
        return root.visible &&
               !pairingSucceeded &&
               isPairingModeActive() &&
               pairingWorkspaceName !== "" &&
               activeSyncController &&
               activeSyncController.workspaceId === pairingWorkspaceName
    }

    function maybeConnectPairingPeer(deviceId, host, port, workspaceName, source) {
        if (!allowPairingBootstrap()) return
        if (!activeSyncController || !activeSyncController.connectToPeer) return
        if (!deviceId || deviceId === "") return
        if (!host || host === "" || !port || port <= 0) return
        if (trimText(workspaceName) === "" || trimText(workspaceName) !== pairingWorkspaceName) return
        if (pairingConnectAttempts[deviceId]) return
        pairingConnectAttempts[deviceId] = true
        root.logPairing("maybeConnectPairingPeer", {
                            deviceId: deviceId,
                            host: host,
                            port: port,
                            workspaceName: workspaceName,
                            source: source
                        })
        activeSyncController.connectToPeer(deviceId, host, port)
    }

    function chooseWorkspaceProposal(workspaceName) {
        const chosenWorkspace = trimText(workspaceName)
        if (chosenWorkspace === "") return
        workspaceProposalName = chosenWorkspace
        workspaceDecisionLocked = true
        awaitingWorkspaceChoice = false
        statusOverride = "Applying workspace choice..."
        root.logPairing("chooseWorkspaceProposal", {
                            chosenWorkspace: chosenWorkspace,
                            peerWorkspaceProposalName: peerWorkspaceProposalName,
                            previousWorkspaceName: previousWorkspaceName
                        })
        sendLocalPagesSnapshot(true)
        Qt.callLater(function() { root.finalizeWorkspaceSwitch() })
    }

    function evaluateWorkspaceChoice() {
        if (!allowPairingBootstrap()) return
        const localValue = trimText(workspaceProposalName)
        const peerValue = trimText(peerWorkspaceProposalName)
        root.logPairing("evaluateWorkspaceChoice", {
                            localWorkspaceProposal: localValue,
                            peerWorkspaceProposal: peerValue,
                            workspaceDecisionLocked: workspaceDecisionLocked,
                            peerCount: activeSyncController ? activeSyncController.peerCount : -1,
                            localDecisionMaker: isLocalDecisionMaker()
                        })
        if (localValue === "") {
            return
        }
        if (workspaceDecisionLocked) {
            root.finalizeWorkspaceSwitch()
            return
        }
        if (peerValue === "") {
            return
        }
        if (localValue === peerValue) {
            root.finalizeWorkspaceSwitch()
            return
        }
        if (isLocalDecisionMaker()) {
            awaitingWorkspaceChoice = true
            statusOverride = "Choose which workspace to keep."
            return
        }
        awaitingWorkspaceChoice = false
        statusOverride = "Waiting for the other device to choose a workspace."
    }

    PairingController {
        id: pairingController

        onPairingFailed: function(reason) {
            statusOverride = reason
        }
    }

    SyncController {
        id: internalSyncController

        onError: function(message) {
            statusOverride = message
        }
    }

    Connections {
        target: activeSyncController
        enabled: root.visible

        property var discovered: ({})

        function onPeerCountChanged() {
            if (activeSyncController.peerCount > 0 && awaitingWorkspaceChoice) {
                Qt.callLater(function() { root.openWorkspaceChooserIfNeeded() })
            }
        }

        function onPeerDiscovered(deviceId, deviceName, workspaceId, host, port) {
            if (!deviceId || deviceId === "") return
            peerDeviceName = deviceName || peerDeviceName
            root.logPairing("peerDiscovered", {
                                deviceId: deviceId,
                                deviceName: deviceName,
                                workspaceId: workspaceId,
                                host: host,
                                port: port,
                                pairingWorkspaceName: pairingWorkspaceName
                            })
            discovered[deviceId] = {
                deviceId: deviceId,
                deviceName: deviceName,
                workspaceName: workspaceId,
                workspaceId: workspaceId,
                host: host,
                port: port
            }
            root.maybeConnectPairingPeer(deviceId, host, port, workspaceId, "peerDiscovered")
        }

        function onPeerHelloReceived(deviceId, deviceName, workspaceName, host, port) {
            peerDeviceName = deviceName || peerDeviceName
            root.logPairing("peerHelloReceived", {
                                deviceId: deviceId,
                                deviceName: deviceName,
                                workspaceName: workspaceName,
                                host: host,
                                port: port,
                                pairingWorkspaceName: pairingWorkspaceName,
                                workspaceProposalName: workspaceProposalName
                            })
            if (workspaceName && workspaceName !== "" && workspaceName !== pairingWorkspaceName) {
                if (mode === "code_enter" || mode === "passphrase" || mode === "code_show") {
                    joinWorkspaceName = workspaceName
                }
            } else if (workspaceName && workspaceName !== "" &&
                       activeSyncController && activeSyncController.workspaceName === "" &&
                       activeSyncController.setWorkspaceName) {
                activeSyncController.setWorkspaceName(workspaceName)
                if (mode === "code_enter" || mode === "passphrase") {
                    joinWorkspaceName = workspaceName
                }
            }
            root.maybeConnectPairingPeer(deviceId, host, port, workspaceName, "peerHelloReceived")
        }

    function onPeerConnected(deviceId) {
        if (!root.visible) return
        root.logPairing("peerConnected", {
                            deviceId: deviceId,
                            mode: mode,
                            awaitingWorkspaceChoice: awaitingWorkspaceChoice,
                            workspaceProposalName: workspaceProposalName
                        })
        if (DataStore && discovered[deviceId]) {
            var d = discovered[deviceId]
            if (d.workspaceName && d.workspaceName !== "") {
                DataStore.savePairedDevice(d.deviceId, d.deviceName || "Paired device", d.workspaceName)
                if (d.host && d.host !== "" && d.port && d.port > 0) {
                    DataStore.updatePairedDeviceEndpoint(d.deviceId, d.host, d.port)
                }
            }
        }

        if (mode === "code_show" || mode === "code_enter" || mode === "passphrase") {
            Qt.callLater(function() { root.evaluateWorkspaceChoice() })
        }

        pagesCursorAt = ""
        pagesCursorId = ""
        deletedPagesCursorAt = ""
        deletedPagesCursorId = ""
        attachmentsCursorAt = ""
        attachmentsCursorId = ""
        sendLocalPagesSnapshot(true)
    }

    function onPageSnapshotReceived(jsonPayload) {
        if (!jsonPayload || jsonPayload === "") {
            return
        }
        var payload
        try {
            payload = JSON.parse(jsonPayload)
        } catch (e) {
            return
        }
        const remoteProposal = root.trimText(payload.workspaceProposal || "")
        const remoteDecisionLocked = payload.workspaceDecisionLocked === true
        const remoteDeviceName = root.trimText(payload.deviceName || "")
        root.logPairing("pageSnapshotReceived", {
                            hasRemoteProposal: remoteProposal !== "",
                            remoteProposal: remoteProposal,
                            localProposal: workspaceProposalName,
                            pairingWorkspaceName: pairingWorkspaceName,
                            remoteDecisionLocked: remoteDecisionLocked,
                            remoteDeviceName: remoteDeviceName
                        })
        if (remoteProposal === "") {
            return
        }
        peerWorkspaceProposalName = remoteProposal
        if (remoteDeviceName !== "") {
            peerDeviceName = remoteDeviceName
        }
        if (remoteDecisionLocked) {
            workspaceProposalName = remoteProposal
            workspaceDecisionLocked = true
            awaitingWorkspaceChoice = false
        }
        Qt.callLater(function() { root.evaluateWorkspaceChoice() })
    }

        function onAttachmentSnapshotReceivedAttachments(attachments) {
            if (!attachments) return
            suppressOutgoingSnapshots = true
            DataStore.applyAttachmentUpdates(attachments)
            Qt.callLater(function() { suppressOutgoingSnapshots = false })
        }

        function onPageSnapshotReceivedPages(pages) {
            if (!pages) return
            suppressOutgoingSnapshots = true
            DataStore.applyPageUpdates(pages)
            Qt.callLater(function() { suppressOutgoingSnapshots = false })
        }

        function onDeletedPageSnapshotReceivedPages(deletedPages) {
            if (!deletedPages) return
            suppressOutgoingSnapshots = true
            DataStore.applyDeletedPageUpdates(deletedPages)
            Qt.callLater(function() { suppressOutgoingSnapshots = false })
        }

        function onBlockSnapshotReceivedBlocks(blocks) {
            if (!blocks) return
            suppressOutgoingSnapshots = true
            DataStore.applyBlockUpdates(blocks)
            Qt.callLater(function() { suppressOutgoingSnapshots = false })
        }
    }

    Connections {
        target: DataStore
        enabled: root.visible

        function onPagesChanged() {
            if (activeSyncController.syncing && !suppressOutgoingSnapshots) {
                scheduleOutgoingSnapshot()
            }
        }

        function onPageContentChanged(pageId) {
            if (activeSyncController.syncing && !suppressOutgoingSnapshots) {
                scheduleOutgoingSnapshot()
            }
        }

        function onAttachmentsChanged() {
            if (activeSyncController.syncing && !suppressOutgoingSnapshots) {
                scheduleOutgoingSnapshot()
            }
        }
    }

    Connections {
        target: activeSyncController
        enabled: root.visible

        function onPeerApprovalRequired(deviceId, deviceName, host, port) {
            root.logPairing("peerApprovalRequired", {
                                deviceId: deviceId,
                                deviceName: deviceName,
                                host: host,
                                port: port,
                                pairingWorkspaceName: pairingWorkspaceName,
                                mode: mode
                            })
            if (!root.allowPairingBootstrap()) return
            if (!activeSyncController || !activeSyncController.approvePeer) return
            activeSyncController.approvePeer(deviceId, true)
            root.logPairing("peerApprovalAutoApproved", {
                                deviceId: deviceId
                            })
        }
    }

    function trimText(value) {
        return value ? value.trim() : ""
    }

    function suggestedWorkspaceName() {
        if (activeSyncController && activeSyncController.workspaceName !== "") {
            return activeSyncController.workspaceName
        }
        return "Shared Workspace"
    }

    function scheduleOutgoingSnapshot() {
        sendLocalPagesSnapshot(false)
    }

    function advanceCursorFrom(items, cursorAtKey, cursorIdKey, cursorAtField, idField) {
        var cursorAt = root[cursorAtKey]
        var cursorId = root[cursorIdKey]
        for (var i = 0; i < items.length; i++) {
            var entry = items[i]
            var updatedAt = entry[cursorAtField] || ""
            var entryId = entry[idField] || ""
            if (cursorAt === "" || updatedAt > cursorAt || (updatedAt === cursorAt && entryId > cursorId)) {
                cursorAt = updatedAt
                cursorId = entryId
            }
        }
        root[cursorAtKey] = cursorAt
        root[cursorIdKey] = cursorId
    }

    function collectAttachmentIdsFromPages(pages) {
        var unique = {}
        var out = []
        if (!pages) return out
        var re = new RegExp("image://attachments/([0-9a-fA-F-]{36})", "g")
        for (var i = 0; i < pages.length; i++) {
            var p = pages[i] || {}
            var md = p.contentMarkdown || ""
            var m
            while ((m = re.exec(md)) !== null) {
                var id = m[1] || ""
                if (id !== "" && !unique[id]) {
                    unique[id] = true
                    out.push(id)
                }
            }
        }
        return out
    }

    function mergeAttachments(primaryList, extraList) {
        var seen = {}
        var out = []

        function add(list) {
            if (!list) return
            for (var i = 0; i < list.length; i++) {
                var entry = list[i] || {}
                var id = entry.attachmentId || entry.id || ""
                if (id === "" || seen[id]) continue
                seen[id] = true
                out.push(entry)
            }
        }

        add(primaryList)
        add(extraList)
        return out
    }

    function sendLocalPagesSnapshot(full) {
        if (!activeSyncController.syncing || activeSyncController.peerCount <= 0) {
            return
        }

        var pages = full ? DataStore.getPagesForSync()
                         : DataStore.getPagesForSyncSince(pagesCursorAt, pagesCursorId)
        var deletedPages = full ? DataStore.getDeletedPagesForSync()
                                : DataStore.getDeletedPagesForSyncSince(deletedPagesCursorAt, deletedPagesCursorId)
        var notebooks = full ? (DataStore.getNotebooksForSync ? DataStore.getNotebooksForSync() : [])
                             : (DataStore.getNotebooksForSyncSince ? DataStore.getNotebooksForSyncSince(notebooksCursorAt, notebooksCursorId) : [])
        var deletedNotebooks = full ? (DataStore.getDeletedNotebooksForSync ? DataStore.getDeletedNotebooksForSync() : [])
                                    : (DataStore.getDeletedNotebooksForSyncSince ? DataStore.getDeletedNotebooksForSyncSince(deletedNotebooksCursorAt, deletedNotebooksCursorId) : [])
        var attachments = full ? DataStore.getAttachmentsForSync()
                               : DataStore.getAttachmentsForSyncSince(attachmentsCursorAt, attachmentsCursorId)

        if (!full && DataStore.getAttachmentsByIds) {
            var neededIds = collectAttachmentIdsFromPages(pages)
            if (neededIds.length > 0) {
                attachments = mergeAttachments(attachments, DataStore.getAttachmentsByIds(neededIds))
            }
        }

        if (!full && (!pages || pages.length === 0) &&
            (!deletedPages || deletedPages.length === 0) &&
            (!notebooks || notebooks.length === 0) &&
            (!deletedNotebooks || deletedNotebooks.length === 0) &&
            (!attachments || attachments.length === 0)) {
            return
        }

        function payloadFor(chunkFull, chunkPages, chunkDeletedPages, chunkNotebooks, chunkDeletedNotebooks, chunkAttachments) {
            return {
                v: 3,
                workspaceId: activeSyncController.workspaceId,
                workspaceProposal: workspaceProposalName,
                workspaceDecisionLocked: workspaceDecisionLocked,
                deviceName: deviceName,
                full: chunkFull === true,
                pages: chunkPages || [],
                deletedPages: chunkDeletedPages || [],
                notebooks: chunkNotebooks || [],
                deletedNotebooks: chunkDeletedNotebooks || [],
                attachments: chunkAttachments || []
            }
        }

        function payloadSize(chunkFull, chunkPages, chunkDeletedPages, chunkNotebooks, chunkDeletedNotebooks, chunkAttachments) {
            return JSON.stringify(
                payloadFor(chunkFull, chunkPages, chunkDeletedPages, chunkNotebooks, chunkDeletedNotebooks, chunkAttachments)
            ).length
        }

        function emitChunk(chunkFull, chunkPages, chunkDeletedPages, chunkNotebooks, chunkDeletedNotebooks, chunkAttachments) {
            activeSyncController.sendPageSnapshot(JSON.stringify(
                payloadFor(chunkFull, chunkPages, chunkDeletedPages, chunkNotebooks, chunkDeletedNotebooks, chunkAttachments)
            ))
        }

        var chunkIndex = 0
        function emitChunkedList(items, category) {
            if (!items || items.length === 0) return
            var current = []
            for (var i = 0; i < items.length; i++) {
                const next = current.concat([items[i]])
                const chunkFull = full === true && chunkIndex === 0
                const size = category === "pages"
                    ? payloadSize(chunkFull, next, [], [], [], [])
                    : category === "deletedPages"
                        ? payloadSize(chunkFull, [], next, [], [], [])
                        : category === "notebooks"
                            ? payloadSize(chunkFull, [], [], next, [], [])
                            : category === "deletedNotebooks"
                                ? payloadSize(chunkFull, [], [], [], next, [])
                                : payloadSize(chunkFull, [], [], [], [], next)
                if (current.length > 0 && size > root.maxSnapshotPayloadBytes) {
                    if (category === "pages") emitChunk(chunkFull, current, [], [], [], [])
                    else if (category === "deletedPages") emitChunk(chunkFull, [], current, [], [], [])
                    else if (category === "notebooks") emitChunk(chunkFull, [], [], current, [], [])
                    else if (category === "deletedNotebooks") emitChunk(chunkFull, [], [], [], current, [])
                    else emitChunk(chunkFull, [], [], [], [], current)
                    chunkIndex += 1
                    current = [items[i]]
                    continue
                }
                current = next
            }
            if (current.length > 0) {
                const chunkFull = full === true && chunkIndex === 0
                if (category === "pages") emitChunk(chunkFull, current, [], [], [], [])
                else if (category === "deletedPages") emitChunk(chunkFull, [], current, [], [], [])
                else if (category === "notebooks") emitChunk(chunkFull, [], [], current, [], [])
                else if (category === "deletedNotebooks") emitChunk(chunkFull, [], [], [], current, [])
                else emitChunk(chunkFull, [], [], [], [], current)
                chunkIndex += 1
            }
        }

        emitChunkedList(pages, "pages")
        emitChunkedList(deletedPages, "deletedPages")
        emitChunkedList(notebooks, "notebooks")
        emitChunkedList(deletedNotebooks, "deletedNotebooks")
        emitChunkedList(attachments, "attachments")

        advanceCursorFrom(pages, "pagesCursorAt", "pagesCursorId", "updatedAt", "pageId")
        advanceCursorFrom(deletedPages, "deletedPagesCursorAt", "deletedPagesCursorId", "deletedAt", "pageId")
        advanceCursorFrom(notebooks, "notebooksCursorAt", "notebooksCursorId", "updatedAt", "notebookId")
        advanceCursorFrom(deletedNotebooks, "deletedNotebooksCursorAt", "deletedNotebooksCursorId", "deletedAt", "notebookId")
        advanceCursorFrom(attachments, "attachmentsCursorAt", "attachmentsCursorId", "updatedAt", "attachmentId")
    }

    function openWorkspaceChooserIfNeeded() {
        if (!awaitingWorkspaceChoice) return
        root.logPairing("openWorkspaceChooserIfNeeded", {
                            awaitingWorkspaceChoice: awaitingWorkspaceChoice,
                            workspaceProposalName: workspaceProposalName,
                            peerWorkspaceProposalName: peerWorkspaceProposalName
                        })
    }

    function finalizeWorkspaceSwitch() {
        const finalWorkspaceName = trimText(workspaceProposalName)
        root.logPairing("finalizeWorkspaceSwitch:start", {
                            finalWorkspaceName: finalWorkspaceName,
                            pairingWorkspaceName: pairingWorkspaceName,
                            peerCount: activeSyncController ? activeSyncController.peerCount : -1,
                            mode: mode
                        })
        if (finalWorkspaceName === "" || finalWorkspaceName === pairingWorkspaceName) {
            return
        }

        if ((mode === "code_show" || mode === "code_enter" || mode === "passphrase") &&
            activeSyncController.peerCount <= 0) {
            return
        }
        if (hasWorkspaceConflict() && !workspaceDecisionLocked) {
            return
        }

        if (activeSyncController.workspaceId === finalWorkspaceName) {
            awaitingWorkspaceChoice = false
            pairingSucceeded = true
            statusOverride = "Pairing complete!"
            root.logPairing("finalizeWorkspaceSwitch:alreadyActive", {
                                workspace: finalWorkspaceName
                            })
            Qt.callLater(function() { root.close() })
            return
        }
        if (!activeSyncController.saveIdentity(finalWorkspaceName, deviceName)) {
            statusOverride = "Failed to apply workspace name"
            root.logPairing("finalizeWorkspaceSwitch:saveIdentityFailed", {
                                workspace: finalWorkspaceName,
                                deviceName: deviceName
                            })
            return
        }
        workspaceId = finalWorkspaceName
        awaitingWorkspaceChoice = false
        pairingSucceeded = true
        pairingConnectAttempts = ({})
        pairingWorkspaceName = ""
        peerWorkspaceProposalName = ""
        peerDeviceName = ""
        workspaceDecisionLocked = false
        mode = "select"
        statusOverride = "Pairing complete!"
        root.logPairing("finalizeWorkspaceSwitch:done", {
                            workspace: finalWorkspaceName,
                            deviceName: deviceName
                        })
        Qt.callLater(function() { root.close() })
    }

    function beginPairingSync() {
        pairingWorkspaceName = trimText(pairingController.workspaceId)
        if (pairingWorkspaceName === "") {
            statusOverride = "Failed to prepare pairing workspace"
            root.logPairing("beginPairingSync:noWorkspace", {})
            return false
        }
        workspaceId = pairingWorkspaceName
        workspaceProposalName = trimText(previousWorkspaceName)
        peerWorkspaceProposalName = ""
        peerDeviceName = ""
        workspaceDecisionLocked = false
        if (workspaceProposalName === "") {
            workspaceProposalName = trimText(suggestedWorkspaceName())
        }
        awaitingWorkspaceChoice = false
        root.logPairing("beginPairingSync", {
                            pairingWorkspaceName: pairingWorkspaceName,
                            workspaceProposalName: workspaceProposalName,
                            previousWorkspaceName: previousWorkspaceName
                        })
        if (!startSyncForWorkspace(pairingWorkspaceName)) {
            statusOverride = "Failed to start sync"
            root.logPairing("beginPairingSync:startSyncFailed", {
                                pairingWorkspaceName: pairingWorkspaceName
                            })
            return false
        }
        return true
    }

    function startSyncForWorkspace(wsName) {
        const resolvedWorkspaceName = trimText(wsName)
        root.logPairing("startSyncForWorkspace", {
                            requestedWorkspace: wsName,
                            resolvedWorkspaceName: resolvedWorkspaceName,
                            currentWorkspaceId: activeSyncController ? activeSyncController.workspaceId : "",
                            syncing: activeSyncController ? activeSyncController.syncing : false
                        })
        if (resolvedWorkspaceName === "") {
            return false
        }
        if (!activeSyncController.configured || activeSyncController.workspaceId !== resolvedWorkspaceName) {
            if (activeSyncController.syncing) {
                activeSyncController.stopSync()
            }
            if (!activeSyncController.configureTransient(resolvedWorkspaceName, deviceName)) {
                return false
            }
        }
        return activeSyncController.startSync()
    }

    function beginNumericCodeSharing() {
        statusOverride = ""
        root.logPairing("beginNumericCodeSharing:clicked", {
                            previousWorkspaceName: previousWorkspaceName,
                            deviceName: deviceName
                        })
        pairingController.configureLocalDevice(deviceName, "", 0)
        pairingController.startPairingAsInitiator("numeric")
        root.logPairing("beginNumericCodeSharing:started", {
                            verificationCode: verificationCode,
                            pairingWorkspaceId: pairingController.workspaceId
                        })
        beginPairingSync()
    }

    function joinWithNumericCode() {
        const code = trimText(codeField.text)
        root.logPairing("joinWithNumericCode:clicked", {
                            codeLength: code.length,
                            previousWorkspaceName: previousWorkspaceName
                        })
        if (code.length !== 6) {
            statusOverride = "Enter a 6-digit code"
            return
        }
        statusOverride = ""
        pairingController.submitCode(code)
        root.logPairing("joinWithNumericCode:submitted", {
                            pairingWorkspaceId: pairingController.workspaceId
                        })
        beginPairingSync()
    }

    function joinWithPassphrase() {
        const passphrase = trimText(passphraseField.text)
        root.logPairing("joinWithPassphrase:clicked", {
                            passphraseLength: passphrase.length,
                            previousWorkspaceName: previousWorkspaceName
                        })
        if (passphrase.length < 4) {
            statusOverride = "Passphrase must be at least 4 characters"
            return
        }

        statusOverride = ""
        pairingController.configureLocalDevice(deviceName, "", 0)
        pairingController.startPairingAsInitiator("passphrase")
        pairingController.submitCode(passphrase)
        root.logPairing("joinWithPassphrase:submitted", {
                            pairingWorkspaceId: pairingController.workspaceId
                        })
        beginPairingSync()
    }

    onOpened: {
        mode = "select"
        statusOverride = ""
        workspaceId = ""
        pairingWorkspaceName = ""
        workspaceProposalName = ""
        peerWorkspaceProposalName = ""
        peerDeviceName = ""
        initialWorkspaceSuggestion = suggestedWorkspaceName()
        previousWorkspaceName = activeSyncController ? activeSyncController.workspaceName : ""
        previousDeviceName = activeSyncController ? activeSyncController.deviceName : deviceName
        awaitingWorkspaceChoice = false
        previousSyncingState = activeSyncController ? activeSyncController.syncing : false
        pairingSucceeded = false
        workspaceDecisionLocked = false
        pairingConnectAttempts = ({})
        codeField.text = ""
        passphraseField.text = ""
        joinWorkspaceName = ""
        root.logPairing("dialogOpened", {
                            previousWorkspaceName: previousWorkspaceName,
                            previousDeviceName: previousDeviceName,
                            previousSyncingState: previousSyncingState
                        })
        pairingController.cancel()
        if (activeSyncController && activeSyncController.syncing) {
            activeSyncController.stopSync()
        }
    }

    onClosed: {
        statusOverride = ""
        pairingController.cancel()
        if (!pairingSucceeded &&
            activeSyncController &&
            previousSyncingState &&
            previousWorkspaceName !== "") {
            root.logPairing("dialogClosed:restorePreviousWorkspace", {
                                previousWorkspaceName: previousWorkspaceName,
                                previousDeviceName: previousDeviceName
                            })
            if (activeSyncController.workspaceId !== previousWorkspaceName) {
                activeSyncController.configureTransient(previousWorkspaceName,
                                                       previousDeviceName !== "" ? previousDeviceName : deviceName)
            }
            activeSyncController.startSync()
        }
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: isMobile ? 0 : 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusLarge
    }

    header: Rectangle {
        height: 52
        color: "transparent"

        RowLayout {
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingMedium

            ToolButton {
                visible: true
                contentItem: Text {
                    text: mode === "select" ? "✕" : "<"
                    color: ThemeManager.text
                    font.pixelSize: 20
                }
                background: Rectangle {
                    color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                    radius: ThemeManager.radiusSmall
                }
                onClicked: {
                    if (mode === "select") {
                        root.close()
                        return
                    }
                    mode = "select"
                    statusOverride = ""
                    pairingController.cancel()
                }
            }

            Text {
                Layout.fillWidth: true
                text: {
                    if (mode === "select") return "Pair Device"
                    if (mode === "code_show") return "Share Pairing Code"
                    if (mode === "code_enter") return "Enter Pairing Code"
                    if (mode === "passphrase") return "Use Passphrase"
                    return "Pair Device"
                }
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeLarge
                font.weight: Font.Medium
                horizontalAlignment: mode === "select" ? Text.AlignHCenter : Text.AlignLeft
            }

            Item { width: 32 }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: ThemeManager.border
        }
    }

    contentItem: Flickable {
        contentHeight: contentColumn.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: contentColumn
            width: parent.width
            spacing: ThemeManager.spacingMedium

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium
                visible: mode === "select"

                Text {
                    Layout.fillWidth: true
                    text: "Choose how to pair the devices. Code and passphrase pairing will automatically keep one of the existing device workspaces."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingMedium

                    PairingOption {
                        width: Math.min(parent.width, 360)
                        icon: "🔢"
                        label: "Show Pairing Code"
                        description: "Create a 6-digit code and pair using an existing device workspace."
                        onClicked: {
                            statusOverride = ""
                            workspaceId = ""
                            root.logPairing("modeSelected", { mode: "code_show" })
                            pairingController.cancel()
                            mode = "code_show"
                        }
                    }

                    PairingOption {
                        width: Math.min(parent.width, 360)
                        icon: "⌨"
                        label: "Enter Pairing Code"
                        description: "Enter a 6-digit code and pair using an existing device workspace."
                        onClicked: {
                            statusOverride = ""
                            workspaceId = ""
                            codeField.text = ""
                            joinWorkspaceName = ""
                            root.logPairing("modeSelected", { mode: "code_enter" })
                            pairingController.configureLocalDevice(deviceName, "", 0)
                            pairingController.startPairingAsResponder()
                            mode = "code_enter"
                        }
                    }

                    PairingOption {
                        width: Math.min(parent.width, 360)
                        icon: "🔐"
                        label: "Use Passphrase"
                        description: "Both devices enter the same passphrase and pair using an existing device workspace."
                        onClicked: {
                            statusOverride = ""
                            workspaceId = ""
                            passphraseField.text = ""
                            joinWorkspaceName = ""
                            root.logPairing("modeSelected", { mode: "passphrase" })
                            pairingController.cancel()
                            mode = "passphrase"
                        }
                    }

                    PairingOption {
                        width: Math.min(parent.width, 360)
                        icon: "🌐"
                        label: "Add via Hostname (Tailscale)"
                        description: "Connect directly using MagicDNS or a reachable IP."
                        onClicked: {
                            statusOverride = ""
                            pairingController.cancel()
                            root.close()
                            root.addViaHostnameRequested()
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium
                visible: mode === "code_show"

                Text {
                    Layout.fillWidth: true
                    text: "Generate a 6-digit code and enter it on the other device."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                Button {
                    Layout.fillWidth: true
                    text: verificationCode === "" ? "Generate Code" : "Regenerate Code"
                    onClicked: beginNumericCodeSharing()
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 84
                    visible: verificationCode !== ""
                    color: ThemeManager.background
                    radius: ThemeManager.radiusSmall
                    border.width: 1
                    border.color: ThemeManager.border

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: ThemeManager.spacingMedium
                        spacing: ThemeManager.spacingSmall

                        Text {
                            text: "Share this code"
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                        }

                        Text {
                            Layout.fillWidth: true
                            text: verificationCode
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeH2
                            font.weight: Font.Bold
                            font.family: ThemeManager.monoFontFamily
                            font.letterSpacing: 4
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    visible: awaitingWorkspaceChoice
                    color: ThemeManager.background
                    radius: ThemeManager.radiusSmall
                    border.width: 1
                    border.color: ThemeManager.border

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: ThemeManager.spacingMedium
                        spacing: ThemeManager.spacingSmall

                        Text {
                            Layout.fillWidth: true
                            text: "Choose which workspace both devices should use."
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            text: "This device: " + (trimText(previousWorkspaceName) !== "" ? previousWorkspaceName : "Unnamed workspace")
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            text: (peerDeviceName !== "" ? peerDeviceName : "Peer device") + ": " +
                                  (trimText(peerWorkspaceProposalName) !== "" ? peerWorkspaceProposalName : "Waiting for workspace name…")
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: ThemeManager.spacingSmall

                            Button {
                                text: "Use This Device's Workspace"
                                enabled: trimText(previousWorkspaceName) !== ""
                                onClicked: root.chooseWorkspaceProposal(previousWorkspaceName)
                            }

                            Button {
                                text: "Use Peer's Workspace"
                                enabled: trimText(peerWorkspaceProposalName) !== ""
                                onClicked: root.chooseWorkspaceProposal(peerWorkspaceProposalName)
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium
                visible: mode === "code_enter"

                Text {
                    Layout.fillWidth: true
                    text: "Enter the 6-digit code from the other device."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                TextField {
                    id: codeField
                    Layout.fillWidth: true
                    Layout.preferredHeight: 56
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: ThemeManager.fontSizeH2
                    font.family: ThemeManager.monoFontFamily
                    font.letterSpacing: 8
                    color: ThemeManager.text
                    maximumLength: 6
                    validator: RegularExpressionValidator { regularExpression: /[0-9]*/ }
                    inputMethodHints: Qt.ImhDigitsOnly
                    placeholderText: "000000"
                }

                Button {
                    Layout.fillWidth: true
                    text: "Pair"
                    enabled: codeField.text.length === 6
                    onClicked: joinWithNumericCode()
                }

                Rectangle {
                    Layout.fillWidth: true
                    visible: trimText(peerWorkspaceProposalName) !== ""
                    color: ThemeManager.background
                    radius: ThemeManager.radiusSmall
                    border.width: 1
                    border.color: ThemeManager.border

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: ThemeManager.spacingMedium
                        spacing: ThemeManager.spacingSmall

                        Text {
                            Layout.fillWidth: true
                            text: hasWorkspaceConflict()
                                ? "Waiting for the other device to choose a workspace."
                                : "The other device proposed workspace: " + peerWorkspaceProposalName
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium
                visible: mode === "passphrase"

                Text {
                    Layout.fillWidth: true
                    text: "Enter the same passphrase on both devices."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                TextField {
                    id: passphraseField
                    Layout.fillWidth: true
                    placeholderText: "Enter passphrase"
                    echoMode: showPassphrase.checked ? TextInput.Normal : TextInput.Password
                }

                CheckBox {
                    id: showPassphrase
                    text: "Show passphrase"
                }

                Button {
                    Layout.fillWidth: true
                    text: "Pair"
                    enabled: trimText(passphraseField.text).length >= 4
                    onClicked: joinWithPassphrase()
                }
            }

            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingSmall
                visible: statusMessage !== "Ready"

                BusyIndicator {
                    Layout.preferredWidth: 24
                    Layout.preferredHeight: 24
                    running: pairingController.pairing
                }

                Text {
                    text: statusMessage
                    color: statusMessage === "Pairing complete!" ? ThemeManager.success : ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                }
            }
        }
    }

    component PairingOption: Rectangle {
        id: pairingOption

        property string icon: ""
        property string label: ""
        property string description: ""

        signal clicked()

        implicitWidth: 180
        implicitHeight: 112
        radius: ThemeManager.radiusSmall
        color: optionMouse.containsMouse ? ThemeManager.surfaceHover : ThemeManager.background
        border.width: 1
        border.color: ThemeManager.border

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingSmall

            Text {
                text: pairingOption.icon
                color: ThemeManager.accent
                font.pixelSize: ThemeManager.fontSizeSmall
                font.weight: Font.Bold
            }

            Text {
                Layout.fillWidth: true
                text: pairingOption.label
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: pairingOption.description
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }
        }

        MouseArea {
            id: optionMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: pairingOption.clicked()
        }
    }

}
