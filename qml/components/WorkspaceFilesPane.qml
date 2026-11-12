import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import zinc

Item {
    id: root
    // Files and Trash rows live in the PageTree; this item owns pickers, confirmations and status.
    implicitHeight: content.implicitHeight
    visible: DataStore.schemaVersion >= 0 && DataStore.workspaceFolder.toString().length > 0
        && (filesBusy || (refreshSummary.length > 0 && statusFresh))
    property string refreshSummary: ""
    // What refreshSummary reports, so logic never matches its (translated) text:
    // "sending" (sendChanges started), "copyQueued" (sendDocument queued) or "".
    property string summaryKind: ""
    property string sentDocumentId: ""
    property string pickerSession: ""
    property bool pickerAddsLink: false
    property string linkCapabilityError: ""
    property string linkCapabilitySession: ""
    property string pendingDeleteId: ""
    property string pendingDeleteName: ""
    property string deleteSession: ""
    property var syncController: null
    property url pendingLinkSource
    property string linkSession: ""
    // A slash command waiting for its picked file: { session, callback(reference, name) }.
    property var pendingReference: null
    // Emitted before a user-initiated file operation so the shell can clear stale errors.
    signal operationStarted()

    function setSummary(text, kind) {
        summaryKind = kind || ""
        refreshSummary = text
    }
    function refresh() {
        // The capability probe creates a symbolic link, so run it once per workspace session.
        if (linkCapabilitySession !== DataStore.attachmentSessionId) {
            linkCapabilitySession = DataStore.attachmentSessionId
            linkCapabilityError = DataStore.localLinkCapabilityError()
        }
    }
    function requestLocalLink(source) {
        if (linkCapabilityError.length > 0) return
        pendingLinkSource = source
        linkSession = DataStore.attachmentSessionId
        linkConfirmation.open()
    }
    function selectedSource(source) {
        if (pickerSession !== DataStore.attachmentSessionId) return
        if (pickerAddsLink) requestLocalLink(source)
        else importSource(source)
    }
    function openEntry(entry) {
        if (!entry || !entry.available || entry.trashed || entry.isDirectory && !entry.linkId) return false
        return entry.linkId ? DataStore.openLocalLink(entry.linkId) : DataStore.openWorkspaceFile(entry.relativePath)
    }
    function removeLink(linkId) {
        const session = DataStore.attachmentSessionId
        operationStarted()
        const removed = DataStore.removeLocalLink(linkId)
        if (session === DataStore.attachmentSessionId)
            setSummary(removed ? qsTr("Local link removed · original target unchanged") : qsTr("Link removal failed · original target unchanged"))
        return removed
    }
    function importSource(source) {
        operationStarted()
        const started = DataStore.startDocumentImport(source)
        if (!started) pendingReference = null
        return started
    }
    // Sends one document now (keep-both on conflict). Paired devices otherwise receive
    // changes automatically through SyncController's automatic document sync.
    function sendDocument(documentId) {
        if (!syncController) return 0
        const session = DataStore.attachmentSessionId
        operationStarted()
        sentDocumentId = documentId
        const count = syncController.sendWorkspaceDocument(documentId, true)
        if (session === DataStore.attachmentSessionId)
            setSummary(count > 0 ? qsTr("Copy queued for %Ln device(s) · awaiting receipt; older devices cannot confirm", "", count) : qsTr("Copy not sent"),
                       count > 0 ? "copyQueued" : "")
        return count
    }
    function showPicker(isFolder, asLink) {
        pickerAddsLink = !!asLink
        if (pickerAddsLink && linkCapabilityError.length > 0) return false
        pendingReference = null
        pickerSession = DataStore.attachmentSessionId
        if (isFolder) folderPicker.open()
        else filePicker.open()
        return true
    }
    // Copies or links a picked file/folder, then calls back with its reference ("doc:<id>" or
    // "link:<id>") so an editor can insert a link to it. Cancelling or failing calls nothing.
    function requestFileReference(isFolder, asLink, callback) {
        if (filesBusy || !showPicker(isFolder, asLink)) return false
        pendingReference = { session: DataStore.attachmentSessionId, callback: callback }
        return true
    }
    function finishReference(reference, name) {
        const pending = pendingReference
        pendingReference = null
        if (pending && reference && pending.session === DataStore.attachmentSessionId) pending.callback(reference, name)
    }
    function requestDelete(entry) {
        pendingDeleteId = entry.documentId
        pendingDeleteName = entry.name
        deleteSession = DataStore.attachmentSessionId
        deleteConfirmation.open()
    }
    function restoreDocument(documentId) {
        const session = DataStore.attachmentSessionId
        operationStarted()
        const restored = DataStore.restoreWorkspaceDocument(documentId)
        if (session === DataStore.attachmentSessionId)
            setSummary(restored ? qsTr("Restored · paired devices restore it when they sync") : qsTr("Restore failed · trashed bytes unchanged"))
        return restored
    }
    // Menu-driven actions.
    readonly property bool filesBusy: DataStore.documentImportBusy || (!!syncController && syncController.documentTransferBusy)
    readonly property bool canSendChanges: !!syncController && syncController.peerCount > 0 && !filesBusy
    function refreshFiles() {
        if (filesBusy) return false
        operationStarted()
        setSummary("")
        return DataStore.startDocumentRefresh()
    }
    function sendChanges() {
        if (!canSendChanges) return false
        operationStarted()
        const started = syncController.sendAllWorkspaceVersions()
        setSummary(started ? qsTr("Sending changes…") : qsTr("Changes not started · finish pending sends and connect receipt-capable devices"),
                   started ? "sending" : "")
        return started
    }
    Component.onCompleted: refresh()
    Connections {
        target: DataStore
        function onDocumentImportFinished(documentId) {
            if (!root.pendingReference) return
            const document = DataStore.workspaceDocuments().find(entry => entry.documentId === documentId)
            root.finishReference(document ? "doc:" + documentId : "", document ? document.name : "")
        }
        function onDocumentRefreshFinished(success, changedCount) {
            root.setSummary(success ? qsTr("Files checked · %Ln updated", "", changedCount) : qsTr("File check incomplete"))
        }
        function onDatabasePathChanged() {
            filePicker.close()
            folderPicker.close()
            linkConfirmation.close()
            deleteConfirmation.close()
            root.deleteSession = ""
            root.pendingDeleteId = ""
            root.linkSession = ""
            root.pendingLinkSource = ""
            root.setSummary("")
            root.sentDocumentId = ""
            root.pendingReference = null
            root.refresh()
        }
    }
    Connections {
        target: root.syncController
        function onDocumentCopyStatus(documentId, message, kind) {
            if (root.summaryKind === "sending") return
            // Incoming copies always show; outgoing ones only for the document this pane sent.
            if (kind === "incoming" || documentId === root.sentDocumentId) root.setSummary(message)
        }
        function onDocumentBatchStatus(message) { root.setSummary(message) }
        function onSyncingChanged() {
            if (!root.syncController.syncing && root.summaryKind === "copyQueued")
                root.setSummary(qsTr("Copy unconfirmed (sync stopped)"))
            if (!root.syncController.syncing && root.summaryKind === "sending")
                root.setSummary(qsTr("Changes unconfirmed (sync stopped)"))
        }
    }
    FileDialog {
        id: filePicker
        objectName: "workspaceCopyFilePicker"
        title: root.pickerAddsLink ? qsTr("Add File Symbolic Link to Workspace") : qsTr("Copy File to Workspace")
        fileMode: FileDialog.OpenFile
        onAccepted: root.selectedSource(selectedFile)
        onRejected: root.pendingReference = null
    }
    FolderDialog {
        id: folderPicker
        objectName: "workspaceCopyFolderPicker"
        title: root.pickerAddsLink ? qsTr("Add Folder Symbolic Link to Workspace") : qsTr("Copy Folder to Workspace")
        onAccepted: root.selectedSource(selectedFolder)
        onRejected: root.pendingReference = null
    }
    ThemedDialog {
        id: linkConfirmation
        objectName: "workspaceLinkConfirmation"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(440, parent ? parent.width - 32 : 440)
        modal: true
        title: qsTr("Add Local Symbolic Link?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        palette.windowText: ThemeManager.text
        palette.text: ThemeManager.text
        palette.button: ThemeManager.surface
        palette.buttonText: ThemeManager.text
        background: Rectangle {
            color: ThemeManager.surface
            border.color: ThemeManager.border
            radius: ThemeManager.radiusMedium
        }
        contentItem: Column {
            spacing: ThemeManager.spacingSmall
            Label {
                objectName: "workspaceLinkWarning"
                width: parent.width
                text: qsTr("This link stays on this device and is not synced. Opening or editing linked files accesses the original files outside this workspace.")
                color: ThemeManager.text
                wrapMode: Text.Wrap
            }
            Label {
                width: parent.width
                text: root.pendingLinkSource.toString()
                color: ThemeManager.textSecondary
                wrapMode: Text.WrapAnywhere
            }
        }
        onAccepted: {
            const source = root.pendingLinkSource
            const session = root.linkSession
            root.linkSession = ""
            root.pendingLinkSource = ""
            if (!session || session !== DataStore.attachmentSessionId) return
            root.operationStarted()
            const linkId = DataStore.createLocalLink(source)
            const link = linkId ? DataStore.localLinks().find(entry => entry.linkId === linkId) : null
            root.finishReference(link ? "link:" + linkId : "", link ? link.name : "")
        }
        onRejected: { root.linkSession = ""; root.pendingLinkSource = ""; root.pendingReference = null }
    }
    ThemedDialog {
        id: deleteConfirmation
        objectName: "workspaceDeleteConfirmation"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(440, parent ? parent.width - 32 : 440)
        modal: true
        title: qsTr("Move to Trash?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        palette.windowText: ThemeManager.text
        palette.text: ThemeManager.text
        palette.button: ThemeManager.surface
        palette.buttonText: ThemeManager.text
        background: Rectangle {
            color: ThemeManager.surface
            border.color: ThemeManager.border
            radius: ThemeManager.radiusMedium
        }
        contentItem: Column {
            Label {
                objectName: "workspaceDeleteWarning"
                width: parent.width
                text: qsTr("Move \"%1\" to this workspace's trash? Paired devices whose copy is unchanged also move it to trash when they sync; devices with edits keep them. Restore it from Trash in the page tree.").arg(root.pendingDeleteName)
                color: ThemeManager.text
                wrapMode: Text.Wrap
            }
        }
        onAccepted: {
            const id = root.pendingDeleteId
            const session = root.deleteSession
            root.deleteSession = ""
            root.pendingDeleteId = ""
            if (!session || session !== DataStore.attachmentSessionId) return
            root.operationStarted()
            root.setSummary(DataStore.deleteWorkspaceDocument(id)
                ? qsTr("Moved to trash · paired devices move it to trash when they sync") : qsTr("Delete failed · nothing was changed"))
        }
        onRejected: { root.deleteSession = ""; root.pendingDeleteId = "" }
    }
    // Status lines are transient: hide them a few seconds after the last change.
    property bool statusFresh: false
    onRefreshSummaryChanged: { statusFresh = refreshSummary.length > 0; statusTimer.restart() }
    Timer {
        id: statusTimer
        interval: 8000
        onTriggered: root.statusFresh = root.filesBusy
    }
    onFilesBusyChanged: if (!filesBusy) statusTimer.restart()
    Column {
        id: content
        width: parent.width
        spacing: ThemeManager.spacingSmall
        Button {
            id: cancelImport
            objectName: "workspaceCancelImport"
            width: parent.width
            text: DataStore.documentRefreshBusy ? qsTr("Cancel check") : qsTr("Cancel copy")
            Accessible.name: qsTr("Cancel file operation")
            visible: DataStore.documentImportBusy
            palette.button: ThemeManager.surface
            palette.buttonText: ThemeManager.text
            onClicked: DataStore.cancelDocumentImport()
        }
        Button {
            id: cancelTransfer
            objectName: "workspaceCancelTransfer"
            width: parent.width
            text: qsTr("Cancel transfer")
            visible: !!root.syncController && root.syncController.documentTransferCancelable
            palette.button: ThemeManager.surface
            palette.buttonText: ThemeManager.text
            onClicked: root.syncController.cancelDocumentTransfers()
        }
        Label {
            id: statusLabel
            objectName: "workspaceFilesStatus"
            width: parent.width
            visible: text.length > 0 && (DataStore.documentImportBusy || root.statusFresh)
            text: DataStore.documentImportBusy ? (DataStore.documentRefreshBusy ? qsTr("Checking files…") : qsTr("Copying…"))
                : root.refreshSummary
            color: ThemeManager.textSecondary
            wrapMode: Text.Wrap
        }
    }
}
