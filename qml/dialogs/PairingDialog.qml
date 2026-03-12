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
    standardButtons: Dialog.Cancel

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
    property bool suppressOutgoingSnapshots: false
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
            if (activeSyncController.peerCount > 0 &&
                (mode === "code_show" || mode === "code_enter" || mode === "passphrase")) {
                statusOverride = "Pairing complete!"
            }
        }

        function onPeerDiscovered(deviceId, deviceName, workspaceId, host, port) {
            if (!deviceId || deviceId === "") return
            discovered[deviceId] = {
                deviceId: deviceId,
                deviceName: deviceName,
                workspaceName: workspaceId,
                workspaceId: workspaceId,
                host: host,
                port: port
            }
        }

        function onPeerHelloReceived(deviceId, deviceName, workspaceName, host, port) {
            if (workspaceName && workspaceName !== "" &&
                activeSyncController && activeSyncController.workspaceName === "" &&
                activeSyncController.setWorkspaceName) {
                activeSyncController.setWorkspaceName(workspaceName)
                if (mode === "code_enter" || mode === "passphrase") {
                    joinWorkspaceName = workspaceName
                }
            }
        }

        function onPeerConnected(deviceId) {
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
                Qt.callLater(function() { root.close() })
            }

            pagesCursorAt = ""
            pagesCursorId = ""
            deletedPagesCursorAt = ""
            deletedPagesCursorId = ""
            attachmentsCursorAt = ""
            attachmentsCursorId = ""
            sendLocalPagesSnapshot(true)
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

    onStatusMessageChanged: {
        if (statusMessage === "Pairing complete!") {
            Qt.callLater(function() { root.close() })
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

    Timer {
        id: outgoingSnapshotTimer
        interval: 150
        repeat: false
        onTriggered: sendLocalPagesSnapshot(false)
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
        outgoingSnapshotTimer.restart()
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

        activeSyncController.sendPageSnapshot(JSON.stringify({
            v: 3,
            workspaceId: activeSyncController.workspaceId,
            full: full === true,
            pages: pages,
            deletedPages: deletedPages,
            notebooks: notebooks,
            deletedNotebooks: deletedNotebooks,
            attachments: attachments
        }))

        advanceCursorFrom(pages, "pagesCursorAt", "pagesCursorId", "updatedAt", "pageId")
        advanceCursorFrom(deletedPages, "deletedPagesCursorAt", "deletedPagesCursorId", "deletedAt", "pageId")
        advanceCursorFrom(notebooks, "notebooksCursorAt", "notebooksCursorId", "updatedAt", "notebookId")
        advanceCursorFrom(deletedNotebooks, "deletedNotebooksCursorAt", "deletedNotebooksCursorId", "deletedAt", "notebookId")
        advanceCursorFrom(attachments, "attachmentsCursorAt", "attachmentsCursorId", "updatedAt", "attachmentId")
    }

    function startSyncForWorkspace(wsName) {
        const resolvedWorkspaceName = trimText(wsName)
        if (resolvedWorkspaceName === "") {
            return false
        }
        if (!activeSyncController.configured || activeSyncController.workspaceId !== resolvedWorkspaceName) {
            if (activeSyncController.syncing) {
                activeSyncController.stopSync()
            }
            if (!activeSyncController.configure(resolvedWorkspaceName, deviceName)) {
                return false
            }
        }
        return activeSyncController.startSync()
    }

    function beginNumericCodeSharing() {
        const name = trimText(shareWorkspaceNameField.text)
        if (name === "") {
            statusOverride = "Workspace name is required"
            return
        }

        statusOverride = ""
        pairingController.configureLocalDevice(deviceName, "", 0)
        pairingController.startPairingAsInitiator("numeric")
        workspaceId = name
        if (!startSyncForWorkspace(name)) {
            statusOverride = "Failed to start sync"
        }
    }

    function joinWithNumericCode() {
        const code = trimText(codeField.text)
        if (code.length !== 6) {
            statusOverride = "Enter a 6-digit code"
            return
        }
        const workspaceName = trimText(joinWorkspaceName)
        if (workspaceName === "") {
            statusOverride = "Workspace name is required. Enter the same workspace name on both devices or wait for it to autofill."
            return
        }

        statusOverride = ""
        pairingController.submitCode(code)
        workspaceId = workspaceName
        if (!startSyncForWorkspace(workspaceName)) {
            statusOverride = "Failed to start sync"
        }
    }

    function joinWithPassphrase() {
        const passphrase = trimText(passphraseField.text)
        if (passphrase.length < 4) {
            statusOverride = "Passphrase must be at least 4 characters"
            return
        }
        const workspaceName = trimText(joinWorkspaceName)
        if (workspaceName === "") {
            statusOverride = "Workspace name is required. Enter the same workspace name on both devices."
            return
        }

        statusOverride = ""
        pairingController.configureLocalDevice(deviceName, "", 0)
        pairingController.startPairingAsInitiator("passphrase")
        pairingController.submitCode(passphrase)
        workspaceId = workspaceName
        if (!startSyncForWorkspace(workspaceName)) {
            statusOverride = "Failed to start sync"
        }
    }

    onOpened: {
        mode = "select"
        statusOverride = ""
        workspaceId = ""
        codeField.text = ""
        passphraseField.text = ""
        shareWorkspaceNameField.text = suggestedWorkspaceName()
        joinWorkspaceName = ""
        pairingController.cancel()
    }

    onClosed: {
        statusOverride = ""
        pairingController.cancel()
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
                visible: mode !== "select"
                contentItem: Text {
                    text: "<"
                    color: ThemeManager.text
                    font.pixelSize: 20
                }
                background: Rectangle {
                    color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                    radius: ThemeManager.radiusSmall
                }
                onClicked: {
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

            Item { width: mode !== "select" ? 32 : 0 }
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
                    text: "Choose how the devices should agree on a workspace. Code and passphrase pairing let one device set the shared workspace name for both."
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
                        description: "Create a 6-digit code and choose the shared workspace name."
                        onClicked: {
                            statusOverride = ""
                            workspaceId = ""
                            shareWorkspaceNameField.text = suggestedWorkspaceName()
                            pairingController.cancel()
                            mode = "code_show"
                        }
                    }

                    PairingOption {
                        width: Math.min(parent.width, 360)
                        icon: "⌨"
                        label: "Enter Pairing Code"
                        description: "Join from a 6-digit code. Leave the workspace name blank to adopt the other device's name."
                        onClicked: {
                            statusOverride = ""
                            workspaceId = ""
                            codeField.text = ""
                            joinWorkspaceName = ""
                            pairingController.configureLocalDevice(deviceName, "", 0)
                            pairingController.startPairingAsResponder()
                            mode = "code_enter"
                        }
                    }

                    PairingOption {
                        width: Math.min(parent.width, 360)
                        icon: "🔐"
                        label: "Use Passphrase"
                        description: "Both devices enter the same passphrase. One device can set the workspace name for both."
                        onClicked: {
                            statusOverride = ""
                            workspaceId = ""
                            passphraseField.text = ""
                            joinWorkspaceName = ""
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
                    text: "Choose the workspace name to send with this pairing. The other device will use it once the devices connect."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                TextField {
                    id: shareWorkspaceNameField
                    Layout.fillWidth: true
                    placeholderText: "Workspace name"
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
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium
                visible: mode === "code_enter"

                Text {
                    Layout.fillWidth: true
                    text: "Enter the code. Leave the workspace name empty if the other device should choose it for both devices."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                TextField {
                    id: joinWorkspaceNameField
                    Layout.fillWidth: true
                    text: joinWorkspaceName
                    placeholderText: "Workspace name (optional)"
                    onTextChanged: joinWorkspaceName = text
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
                    text: "Join Workspace"
                    enabled: codeField.text.length === 6
                    onClicked: joinWithNumericCode()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium
                visible: mode === "passphrase"

                Text {
                    Layout.fillWidth: true
                    text: "Enter the same passphrase on both devices. One device can choose the workspace name and the other can leave it blank."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                TextField {
                    Layout.fillWidth: true
                    text: joinWorkspaceName
                    placeholderText: "Workspace name (optional)"
                    onTextChanged: joinWorkspaceName = text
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
                    text: "Join Workspace"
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
