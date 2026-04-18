import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import zinc
import Zinc 1.0
import "components"
import "dialogs"

ApplicationWindow {
    id: root
    

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    width: 1200
    height: 800
    minimumWidth: 400
    minimumHeight: 600
    visible: true
    title: currentPage ? (root.displayPageTitle(currentPage.id, currentPage.title) + " - Zinc") : "Zinc"
    color: ThemeManager.background
    
    property var currentPage: null
    property bool sidebarCollapsed: false
    property bool sidebarActionsCollapsed: false
    property bool debugSidebarResizeLogging: false
    property bool mobileSidebarActionsCollapsed: false
    property var mobilePagesList: []  // Reactive list for mobile
    property bool startupPageAppliedDesktop: false
    property bool startupPageAppliedMobile: false
    property var pendingStartupCursorHint: null
    property int pendingSearchBlockIndex: -1
    property string pendingSearchBlockId: ""
    readonly property bool debugSearchUi: Qt.application.arguments.indexOf("--debug-search-ui") !== -1
    readonly property bool debugUi: Qt.application.arguments.indexOf("--debug-ui") !== -1
    readonly property bool debugSyncUi: Qt.application.arguments.indexOf("--debug-sync-ui") !== -1
    property int suppressOutgoingSnapshots: 0
    property int fullSnapshotReconnectIntervalMs: 15000
    property var fullSnapshotSentAtByDeviceId: ({})
    property var pendingCursorPersist: null
    property int editorMode: 0 // 0=hybrid, 1=plaintext markdown
    property var viewBackHistory: []
    property var viewForwardHistory: []
    readonly property bool pairingFlowActive: pairingDialog && pairingDialog.visible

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
    property int realtimeSnapshotDebounceMs: 75
    property int fallbackSnapshotDebounceMs: 200
    property int remoteEchoSuppressMs: 900
    property int remoteEchoSuppressUntilMs: 0
    property int realtimeSnapshotMinIntervalMs: 280
    property int fallbackSnapshotMinIntervalMs: 400
    property int lastOutgoingSnapshotSentAtMs: 0
    property bool outgoingSnapshotInFlight: false
    property bool outgoingSnapshotPending: false
    property bool outgoingSnapshotPendingFull: false
    property string outgoingSnapshotPendingReason: ""
    property var _lastSentByPageId: ({})
    property var _lastLocalManifest: []
    property var _lastLocalAttachmentManifest: []

    property var _pendingIncomingPages: []
    property var _pendingIncomingDeletedPages: []
    property var _pendingIncomingNotebooks: []
    property var _pendingIncomingDeletedNotebooks: []
    property var _pendingIncomingAttachments: []
    property var _pendingIncomingBlocks: []

    function resetSyncSessionState() {
        pagesCursorAt = ""
        pagesCursorId = ""
        deletedPagesCursorAt = ""
        deletedPagesCursorId = ""
        notebooksCursorAt = ""
        notebooksCursorId = ""
        deletedNotebooksCursorAt = ""
        deletedNotebooksCursorId = ""
        attachmentsCursorAt = ""
        attachmentsCursorId = ""
        _lastSentByPageId = ({})
        fullSnapshotSentAtByDeviceId = ({})
        blockedReconnectUntilByDeviceId = ({})
        repairPromptedUntilByDeviceId = ({})
        repairRejectedByDeviceId = ({})
        _pendingIncomingPages = []
        _pendingIncomingDeletedPages = []
        _pendingIncomingNotebooks = []
        _pendingIncomingDeletedNotebooks = []
        _pendingIncomingAttachments = []
        _pendingIncomingBlocks = []
        incomingSnapshotCoalesceTimer.stop()
    }

    SyncController {
        id: appSyncController

        onError: function(message) {
            console.log("SYNC: error", message)
        }

        onSyncingChanged: console.log("SYNC: syncing=", appSyncController.syncing, "peerCount=", appSyncController.peerCount)
    }
    
    // Detect mobile (Android) vs desktop
    readonly property bool isMobile: Qt.platform.os === "android" || Qt.platform.os === "ios" || width < 600
    readonly property bool isMobilePlatform: Qt.platform.os === "android" || Qt.platform.os === "ios"
    readonly property bool gammaRaySafeModeEnabled: (typeof gammaRaySafeMode !== "undefined") && !!gammaRaySafeMode
    readonly property bool syncDisabled: Qt.application.arguments.indexOf("--no-sync") !== -1 || gammaRaySafeModeEnabled
    readonly property bool databaseActive: DataStore && DataStore.schemaVersion >= 0
    readonly property bool windowPositionPersistenceEnabled: Qt.application.name !== "zinc_qml_tests"
    readonly property bool debugWindowGeometry: Qt.application.arguments.indexOf("--debug-window-geometry") !== -1
    readonly property string windowPlatformPlugin: (Qt.platform && Qt.platform.pluginName) ? Qt.platform.pluginName : ""
    property bool windowGeometryPersistenceStarted: false
    property bool windowGeometryRestoreInProgress: false
    readonly property int windowGeometryPersistDebounceMs: 120

    Settings {
        id: windowPositionSettings
        category: "WindowGeometry"
    }

    function canPersistWindowGeometry() {
        const enabled = !root.isMobilePlatform
                && root.windowPositionPersistenceEnabled
                && GeneralPreferences.rememberWindowPositionOnStartup
        if (root.debugWindowGeometry) {
            console.log("WINDOW_GEOMETRY: canPersist=", enabled,
                        "isMobile=", root.isMobile,
                        "isMobilePlatform=", root.isMobilePlatform,
                        "plugin=", root.windowPlatformPlugin,
                        "prefsEnabled=", GeneralPreferences.rememberWindowPositionOnStartup,
                        "testsEnabled=", root.windowPositionPersistenceEnabled)
        }
        return enabled
    }

    function canPersistWindowPosition() {
        if (!root.canPersistWindowGeometry()) return false
        if (root.windowPlatformPlugin.indexOf("wayland") !== -1) return false
        return true
    }

    function restoreWindowGeometry() {
        root.windowGeometryPersistenceStarted = true
        if (!root.canPersistWindowGeometry()) {
            if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: restore skipped")
            return
        }

        root.windowGeometryRestoreInProgress = true
        const rawX = windowPositionSettings.value("x", NaN)
        const rawY = windowPositionSettings.value("y", NaN)
        const rawWidth = windowPositionSettings.value("width", NaN)
        const rawHeight = windowPositionSettings.value("height", NaN)
        const savedX = Number(rawX)
        const savedY = Number(rawY)
        const savedWidth = Number(rawWidth)
        const savedHeight = Number(rawHeight)
        if (root.debugWindowGeometry) {
            console.log("WINDOW_GEOMETRY: restore read rawX=", rawX, "type=", typeof rawX,
                        "rawY=", rawY, "type=", typeof rawY,
                        "rawW=", rawWidth, "type=", typeof rawWidth,
                        "rawH=", rawHeight, "type=", typeof rawHeight)
            console.log("WINDOW_GEOMETRY: restore numeric x=", savedX,
                        "y=", savedY, "w=", savedWidth, "h=", savedHeight)
        }

        scheduleLater(function() {
            if (root.canPersistWindowPosition()) {
                if (isFinite(savedX)) root.x = savedX
                if (isFinite(savedY)) root.y = savedY
            } else if (root.debugWindowGeometry) {
                console.log("WINDOW_GEOMETRY: restore position skipped for platform plugin=", root.windowPlatformPlugin)
            }
            if (isFinite(savedWidth)) root.width = Math.max(root.minimumWidth, savedWidth)
            if (isFinite(savedHeight)) root.height = Math.max(root.minimumHeight, savedHeight)
            if (root.debugWindowGeometry) {
                console.log("WINDOW_GEOMETRY: restore applied x=", root.x,
                            "y=", root.y,
                            "w=", root.width,
                            "h=", root.height)
            }
            windowGeometryRestoreTimer.restart()
        })
    }

    function logWindowGeometryStartupState() {
        console.log("WINDOW_GEOMETRY: startup",
                    "debug=", root.debugWindowGeometry,
                    "isMobile=", root.isMobile,
                    "rememberPref=", GeneralPreferences.rememberWindowPositionOnStartup,
                    "testsEnabled=", root.windowPositionPersistenceEnabled,
                    "args=", Qt.application.arguments.join(" "))
    }

    function persistWindowGeometry() {
        if (!root.canPersistWindowGeometry()) {
            if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: persist skipped (disabled)")
            return
        }
        if (!root.windowGeometryPersistenceStarted) {
            if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: persist skipped (startup not initialized)")
            return
        }
        if (root.windowGeometryRestoreInProgress) {
            if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: persist skipped (restore in progress)")
            return
        }
        if (!root.visible) {
            if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: persist skipped (not visible)")
            return
        }
        if (root.debugWindowGeometry) {
            console.log("WINDOW_GEOMETRY: persist write x=", root.x,
                        "y=", root.y,
                        "w=", root.width,
                        "h=", root.height)
        }
        if (root.canPersistWindowPosition()) {
            windowPositionSettings.setValue("x", root.x)
            windowPositionSettings.setValue("y", root.y)
        } else if (root.debugWindowGeometry) {
            console.log("WINDOW_GEOMETRY: persist position skipped for platform plugin=", root.windowPlatformPlugin)
        }
        windowPositionSettings.setValue("width", root.width)
        windowPositionSettings.setValue("height", root.height)
    }

    function scheduleWindowGeometryPersist() {
        if (!root.canPersistWindowGeometry()) return
        if (!root.windowGeometryPersistenceStarted) return
        if (root.windowGeometryRestoreInProgress) return
        if (!root.visible) return
        windowGeometryPersistTimer.restart()
    }

    onXChanged: root.scheduleWindowGeometryPersist()
    onYChanged: root.scheduleWindowGeometryPersist()
    onWidthChanged: root.scheduleWindowGeometryPersist()
    onHeightChanged: root.scheduleWindowGeometryPersist()

    Timer {
        id: windowGeometryPersistTimer
        interval: root.windowGeometryPersistDebounceMs
        repeat: false
        onTriggered: root.persistWindowGeometry()
    }

    Timer {
        id: windowGeometryRestoreTimer
        interval: 250
        repeat: false
        onTriggered: {
            root.windowGeometryRestoreInProgress = false
            if (root.debugWindowGeometry) {
                console.log("WINDOW_GEOMETRY: restore settled x=", root.x,
                            "y=", root.y,
                            "w=", root.width,
                            "h=", root.height)
            }
            root.persistWindowGeometry()
        }
    }

    Connections {
        target: DataStore

        function onSchemaVersionChanged() {
            if (!DataStore || DataStore.schemaVersion >= 0) return
            root.currentPage = null
            root.viewBackHistory = []
            root.viewForwardHistory = []
            root.pendingStartupCursorHint = null
            root.pendingSearchBlockIndex = -1
            root.pendingSearchBlockId = ""
            if (pageTree) pageTree.selectedPageId = ""
            if (typeof mobilePageTree !== "undefined" && mobilePageTree) mobilePageTree.selectedPageId = ""
            if (blockEditor && blockEditor.clearPage) blockEditor.clearPage()
            if (markdownEditor && markdownEditor.clearPage) markdownEditor.clearPage()
            if (mobileStack && mobileStack.depth > 1) {
                while (mobileStack.depth > 1) mobileStack.pop()
            }
        }
    }

    Connections {
        target: GeneralPreferences

        function onViewHistoryDepthChanged() {
            root.viewBackHistory = root.trimHistoryStack(root.viewBackHistory || [])
            root.viewForwardHistory = root.trimHistoryStack(root.viewForwardHistory || [])
        }
    }
    
    // Keyboard shortcuts (desktop)
    Shortcut {
        sequence: ShortcutPreferences.newPageShortcut
        enabled: !isMobile && root.databaseActive
        context: Qt.ApplicationShortcut
        onActivated: pageTree.createPage("")
    }
    
    Shortcut {
        sequence: ShortcutPreferences.findShortcut
        enabled: !isMobile
        context: Qt.ApplicationShortcut
        onActivated: searchDialog.open()
    }
    
    Shortcut {
        sequence: ShortcutPreferences.toggleSidebarShortcut
        enabled: !isMobile
        onActivated: sidebarCollapsed = !sidebarCollapsed
    }

    Shortcut {
        enabled: !isMobile
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.focusPageTreeShortcut
        onActivated: {
            sidebarCollapsed = false
            pageTree.focusTree()
        }
    }

    ShortcutsDialog {
        id: shortcutsDialog
    }

    Shortcut {
        enabled: !isMobile
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.showShortcutHelpShortcut
        onActivated: shortcutsDialog.open()
    }

    Shortcut {
        enabled: !isMobile
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.focusDocumentEndShortcut
        onActivated: {
            if (blockEditor && blockEditor.focusDocumentEnd) {
                blockEditor.focusDocumentEnd()
            }
        }
    }

    Shortcut {
        enabled: !isMobile
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.openSettingsShortcut
        onActivated: settingsDialog.open()
    }
    
    // Mobile layout using StackView
    StackView {
        id: mobileStack
        anchors.fill: parent
        visible: isMobile
        initialItem: mobileNotesListComponent
        
        // Handle Android back button
        Keys.onBackPressed: function(event) {
            if (mobileStack.depth > 1) {
                mobileStack.pop()
                event.accepted = true
            }
        }
    }
    
    // Mobile notes list page
    Component {
        id: mobileNotesListComponent
        
        Page {
            background: Rectangle { color: ThemeManager.background }
            
            header: ToolBar {
                background: Rectangle { 
                    color: ThemeManager.surface 
                    height: 48
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: ThemeManager.border
                    }
                }
                
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    
                    Rectangle {
                        width: 32
                        height: 32
                        Layout.alignment: Qt.AlignVCenter
                        radius: ThemeManager.radiusSmall
                        color: ThemeManager.accent
                        
                        Text {
                            anchors.centerIn: parent
                            text: "Z"
                            color: "white"
                            font.pixelSize: ThemeManager.fontSizeLarge
                            font.bold: true
                        }
                    }
                    
                    Text {
                        Layout.fillWidth: true
                        text: "My Notes"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeXLarge
                        font.weight: Font.Medium
                        Layout.alignment: Qt.AlignVCenter
                    }

                    SyncButtons {
                        Layout.alignment: Qt.AlignVCenter
                        autoSyncEnabled: SyncPreferences.autoSyncEnabled
                        compact: false
                        onManualSyncRequested: root.requestManualSync()
                        onSettingsRequested: settingsDialog.open()
                    }
                }
            }
            
            ColumnLayout {
                anchors.fill: parent                                
                spacing: ThemeManager.spacingSmall

                MobileSidebarActions {
                    Layout.fillWidth: true
                    Layout.margins: ThemeManager.spacingSmall
                    Layout.topMargin: 20

                    collapsed: mobileSidebarActionsCollapsed
                    sortMode: mobilePageTree.sortMode
                    canCreate: root.databaseActive

                    onNewPageRequested: mobilePageTree.createPage("")
                    onFindRequested: searchDialog.open()
                    onNewNotebookRequested: pageTree.beginNewNotebook()
                    onSortModeRequested: function(mode) { mobilePageTree.sortMode = mode }
                    onCollapseRequested: mobileSidebarActionsCollapsed = !mobileSidebarActionsCollapsed
                }

                // Notes list
                PageTree {
                    id: mobilePageTree
                    objectName: "mobilePageTree"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                    showNewPageButton: false
                    showNewNotebookButton: false
                    showSortButton: false
                    showExpandArrowsAlways: true
                    actionsAlwaysVisible: true
                    actionButtonSize: 44
                    activateOnSingleTap: false

                    onNewNotebookRequested: mobilePageTree.beginNewNotebook()

                    onPageSelected: function(pageId, title) {
                        root.navigateToPage(pageId, {
                            recordHistory: true,
                            syncSelection: false,
                            openMobileEditor: true
                        })
                    }
                }

                Connections {
                    target: mobilePageTree
                    function onPagesChanged() {
                        root.applyStartupPageMobile()
                    }
                }
            }
            
            // Floating action button
            Rectangle {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: ThemeManager.spacingLarge
                width: 56
                height: 56
                radius: 28
                color: fabMouse.pressed ? ThemeManager.accentHover : ThemeManager.accent
                
                Text {
                    anchors.centerIn: parent
                    text: "+"
                    color: "white"
                    font.pixelSize: 28
                    font.weight: Font.Light
                }
                
                MouseArea {
                    id: fabMouse
                    anchors.fill: parent
                    onClicked: {
                        // Create new page using pageTree and navigate to it
                        mobilePageTree.createPage("")
                        // pageTree will emit pageSelected which we handle
                    }
                }
                
                layer.enabled: true
                layer.effect: Item {} // Simple shadow placeholder
            }
        }
    }
    
    // Mobile editor page
    Component {
        id: mobileEditorComponent
        
        Page {
            background: Rectangle { color: ThemeManager.background }
            
            header: ToolBar {
                background: Rectangle { 
                    color: ThemeManager.surface
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: ThemeManager.border
                    }
                }
                
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    
                    ToolButton {
                        contentItem: Text {
                            text: "←"
                            color: ThemeManager.text
                            font.pixelSize: 24
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }
                        onClicked: mobileStack.pop()
                    }
                    
                    Text {
                        Layout.fillWidth: true
                        text: root.currentPage ? root.displayPageTitle(root.currentPage.id, root.currentPage.title) : "Note"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeLarge
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    
                    ToolButton {
                        contentItem: Text {
                            text: "⋯"
                            color: ThemeManager.text
                            font.pixelSize: 20
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }
                    }
                }
            }
            
            BlockEditor {
                id: mobileBlockEditor
                anchors.fill: parent
                enabled: root.databaseActive
                pageTitle: root.currentPage ? root.displayPageTitle(root.currentPage.id, root.currentPage.title) : ""
                availablePages: pageTree.getAllPages()
                realtimeSyncEnabled: root.bothAutoSyncEnabled
                debugSyncUi: root.debugSyncUi
                showRemoteCursor: root.bothAutoSyncEnabled
                remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                
                Component.onCompleted: {
                    if (root.currentPage) {
                        loadPage(root.currentPage.id)
                        scheduleLater(function() {
                            if (root.pendingSearchBlockIndex >= 0 || (root.pendingSearchBlockId && root.pendingSearchBlockId !== "")) {
                                mobileBlockEditor.focusSearchResult(root.pendingSearchBlockId, root.pendingSearchBlockIndex)
                                root.pendingSearchBlockIndex = -1
                                root.pendingSearchBlockId = ""
                            }
                            root.applyPendingStartupFocusIfAny(mobileBlockEditor, root.currentPage.id)
                        })
                    }
                }
                
                onTitleEdited: function(newTitle) {
                    if (root.currentPage) {
                        root.currentPage.title = newTitle
                        root.previewPageTitleInTrees(root.currentPage.id, newTitle)
                        root.localTitlePreviewPageId = root.currentPage.id
                        root.localTitlePreviewValue = newTitle
                        if (root.debugSyncUi) {
                            console.log("SYNCUI: titleEdited mobile pageId=", root.currentPage.id,
                                        "titlePreview=", newTitle)
                        }
                        presenceTimer.restart()
                    }
                }

                onTitleEditingFinished: function(pageId, newTitle) {
                    if (!pageId || pageId === "") return
                    root.commitPageTitleInTrees(pageId, newTitle)
                    root.localTitlePreviewPageId = ""
                    root.localTitlePreviewValue = ""
                    if (root.debugSyncUi) {
                        console.log("SYNCUI: titleEditingFinished mobile pageId=", pageId,
                                    "committedTitle=", newTitle)
                    }
                    presenceTimer.restart()
                }

                onExternalLinkRequested: function(url) {
                    if (!url || url === "") return
                    Qt.openUrlExternally(url)
                }

                onShowPagePicker: function(blockIndex) {
                    mobilePagePickerDialog.pages = pageTree.getAllPages()
                    mobilePagePickerDialog.open()
                    mobilePagePickerDialog._targetEditor = mobileBlockEditor
                }

                onNavigateToPage: function(targetPageId) {
                    if (!targetPageId || targetPageId === "") return
                    root.navigateToPage(targetPageId, {
                        recordHistory: true,
                        syncSelection: true,
                        openMobileEditor: false
                    })
                }

                onCreateChildPageRequested: function(title, blockIndex) {
                    if (!title || title === "") return
                    var newId = pageTree.createPage(mobileBlockEditor.pageId, {
                        selectAfterCreate: false,
                        initialTitle: title
                    })
                    if (!newId || newId === "") return
                    const created = DataStore && DataStore.getPage ? DataStore.getPage(newId) : null
                    const actualTitle = created && created.title ? created.title : title
                    mobileBlockEditor.setLinkAtIndex(blockIndex, newId, actualTitle)
                    if (GeneralPreferences.jumpToNewPageOnCreate) {
                        pageTree.selectPage(newId)
                    }
                }

                onCreateChildPageInlineRequested: function(title, blockIndex, replaceStart, replaceEnd) {
                    if (!title || title === "") return
                    var newId = pageTree.createPage(mobileBlockEditor.pageId, {
                        selectAfterCreate: false,
                        initialTitle: title
                    })
                    if (!newId || newId === "") return
                    const created = DataStore && DataStore.getPage ? DataStore.getPage(newId) : null
                    const actualTitle = created && created.title ? created.title : title
                    if (mobileBlockEditor && mobileBlockEditor.insertPageLinkAt) {
                        mobileBlockEditor.insertPageLinkAt(blockIndex, replaceStart, replaceEnd, newId, actualTitle)
                    }
                    if (GeneralPreferences.jumpToNewPageOnCreate) {
                        pageTree.selectPage(newId)
                    }
                }

                onCursorMoved: function(blockIndex, cursorPos) {
                    const pageId = mobileBlockEditor.pageId
                    if (root.localCursorPageId === pageId &&
                        root.localCursorBlockIndex === blockIndex &&
                        root.localCursorPos === cursorPos) {
                        return
                    }
                    root.localCursorPageId = pageId
                    root.localCursorBlockIndex = blockIndex
                    root.localCursorPos = cursorPos
                    if (blockIndex >= 0) {
                        root.scheduleCursorPersist(pageId, blockIndex, cursorPos)
                    }
                    presenceTimer.restart()
                }

                onContentSaved: function(pageId) {
                    if (root.debugSyncUi) console.log("SYNCUI: mobileBlockEditor contentSaved -> scheduleOutgoingSnapshot pageId=", pageId)
                    root.scheduleOutgoingSnapshot()
                }
            }
            
            PagePickerDialog {
                id: mobilePagePickerDialog
                parent: Overlay.overlay
                visible: false

                property var _targetEditor: null

                onPageSelected: function(pageId, pageTitle) {
                    if (_targetEditor) {
                        _targetEditor.setLinkTarget(pageId, pageTitle)
                    }
                }
            }
        }
    }
    
    // Desktop layout using SplitView
    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal
        visible: !isMobile
        
        handle: Item {
            implicitWidth: 8
            Rectangle {
                width: 1
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                color: ThemeManager.border
            }
        }
        
        // Sidebar
        Rectangle {
            id: sidebar
            
            SplitView.preferredWidth: sidebarCollapsed ? ThemeManager.sidebarCollapsedWidth : ThemeManager.sidebarWidth
            SplitView.minimumWidth: ThemeManager.sidebarCollapsedWidth
            SplitView.maximumWidth: 400
            
            color: ThemeManager.surface
            
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingSmall
                spacing: ThemeManager.spacingSmall
                
                // Workspace header
                RowLayout {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingSmall
                    
                    Rectangle {
                        width: 28
                        height: 28
                        radius: ThemeManager.radiusSmall
                        color: ThemeManager.accent
                        
                        Text {
                            anchors.centerIn: parent
                            text: "Z"
                            color: "white"
                            font.pixelSize: ThemeManager.fontSizeLarge
                            font.bold: true
                        }
                    }
                    
                    Text {
                        Layout.fillWidth: true
                        text: "My Notes"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                        visible: !sidebarCollapsed
                    }
                    
                    SyncButtons {
                        visible: !sidebarCollapsed
                        autoSyncEnabled: SyncPreferences.autoSyncEnabled
                        compact: true
                        onManualSyncRequested: root.requestManualSync()
                        onSettingsRequested: settingsDialog.open()
                    }

	                    ToolButton {
	                        objectName: "sidebarToggleButton"
	                        width: 24
	                        height: 24

	                        contentItem: Text {
	                            text: sidebarCollapsed ? "⟩" : "⟨"
	                            color: ThemeManager.textSecondary
	                            font.pixelSize: ThemeManager.fontSizeNormal
	                            horizontalAlignment: Text.AlignHCenter
	                            verticalAlignment: Text.AlignVCenter
	                        }

	                        background: Rectangle {
	                            radius: ThemeManager.radiusSmall
	                            color: parent.hovered ? ThemeManager.surfaceHover : "transparent"
	                        }

	                        ToolTip.visible: hovered
	                        ToolTip.text: sidebarCollapsed
	                            ? "Expand sidebar (Ctrl+\\)"
	                            : "Collapse sidebar (Ctrl+\\)"

	                        Accessible.name: sidebarCollapsed ? "Expand sidebar" : "Collapse sidebar"

	                        onClicked: sidebarCollapsed = !sidebarCollapsed
	                    }

	                    ToolButton {
	                        objectName: "sidebarActionsToggleButton"
	                        width: 24
	                        height: 24
	                        visible: !sidebarCollapsed

	                        contentItem: Text {
	                            text: sidebarActionsCollapsed ? "▾" : "▴"
	                            color: ThemeManager.textSecondary
	                            font.pixelSize: ThemeManager.fontSizeSmall
	                            horizontalAlignment: Text.AlignHCenter
	                            verticalAlignment: Text.AlignVCenter
	                        }

	                        background: Rectangle {
	                            radius: ThemeManager.radiusSmall
	                            color: parent.hovered ? ThemeManager.surfaceHover : "transparent"
	                        }

	                        ToolTip.visible: hovered
	                        ToolTip.text: sidebarActionsCollapsed
	                            ? "Expand actions"
	                            : "Collapse actions"

	                        Accessible.name: sidebarActionsCollapsed
	                            ? "Expand actions"
	                            : "Collapse actions"

	                        onClicked: sidebarActionsCollapsed = !sidebarActionsCollapsed
	                    }
                }
                
                DesktopSidebarActions {
                    Layout.fillWidth: true
                    Layout.preferredHeight: visible ? implicitHeight : 0
                    Layout.maximumHeight: Layout.preferredHeight
                    visible: !sidebarActionsCollapsed
                    collapsed: sidebarActionsCollapsed
                    debugResizeLogging: root.debugSidebarResizeLogging
                    sortMode: pageTree.sortMode
                    canCreate: root.databaseActive

                    onNewPageRequested: pageTree.createPage("")
                    onFindRequested: searchDialog.open()
                    onNewNotebookRequested: pageTree.beginNewNotebook()
                    onSortModeRequested: function(mode) { pageTree.sortMode = mode }
                }

                // Page tree
                PageTree {
                    id: pageTree
                    objectName: "pageTree"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                    visible: !sidebarCollapsed
                    showNewPageButton: false
                    showNewNotebookButton: false
                    showSortButton: false

                    onNewNotebookRequested: mobilePageTree.beginNewNotebook()

                    onPageActivatedByKeyboard: function(pageId, title) {
                        scheduleLater(() => blockEditor.focusContent())
                    }
                    
                    onPageSelected: function(pageId, title) {
                        root.navigateToPage(pageId, {
                            recordHistory: true,
                            syncSelection: false,
                            openMobileEditor: true
                        })
                    }
                    
                    onPagesChanged: {
                        root.mobilePagesList = pageTree.getAllPages()
                    }
                }

                Connections {
                    target: pageTree
                    function onPagesChanged() {
                        root.applyStartupPageDesktop()
                    }
                }
                
                // Collapsed sidebar icon
                Item {
                    Layout.fillHeight: true
                    visible: sidebarCollapsed
                }
            }
        }
        
        // Main content
        Rectangle {
            SplitView.fillWidth: true
            color: ThemeManager.background

            Item {
                anchors.fill: parent

                StackLayout {
                    id: editorStack
                    anchors.fill: parent
                    currentIndex: root.editorMode === 1 ? 1 : 0

                    BlockEditor {
                        id: blockEditor
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        topRightReservedWidth: editorHeaderActions.width + ThemeManager.spacingSmall * 3
                        enabled: root.databaseActive
                        pageTitle: currentPage ? root.displayPageTitle(currentPage.id, currentPage.title) : ""
                        availablePages: pageTree.getAllPages()
                        realtimeSyncEnabled: root.bothAutoSyncEnabled
                        debugSyncUi: root.debugSyncUi
                        showRemoteCursor: root.bothAutoSyncEnabled
                        remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                        remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                        remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                        remoteCursors: appSyncController ? appSyncController.remoteCursors : []

                        onTitleEdited: function(newTitle) {
                            if (currentPage) {
                                currentPage.title = newTitle
                                root.previewPageTitleInTrees(currentPage.id, newTitle)
                                root.localTitlePreviewPageId = currentPage.id
                                root.localTitlePreviewValue = newTitle
                                if (root.debugSyncUi) {
                                    console.log("SYNCUI: titleEdited block pageId=", currentPage.id,
                                                "titlePreview=", newTitle)
                                }
                                presenceTimer.restart()
                            }
                        }

                        onTitleEditingFinished: function(pageId, newTitle) {
                            if (!pageId || pageId === "") return
                            root.commitPageTitleInTrees(pageId, newTitle)
                            root.localTitlePreviewPageId = ""
                            root.localTitlePreviewValue = ""
                            if (root.debugSyncUi) {
                                console.log("SYNCUI: titleEditingFinished block pageId=", pageId,
                                            "committedTitle=", newTitle)
                            }
                            presenceTimer.restart()
                        }

                        onExternalLinkRequested: function(url) {
                            if (!url || url === "") return
                            Qt.openUrlExternally(url)
                        }

                        onShowPagePicker: function(blockIndex) {
                            pagePickerDialog.pages = pageTree.getAllPages()
                            pagePickerDialog.open()
                            pagePickerDialog._targetEditor = blockEditor
                        }

                        onNavigateToPage: function(targetPageId) {
                            if (!targetPageId || targetPageId === "") return
                            root.navigateToPage(targetPageId, {
                                recordHistory: true,
                                syncSelection: true,
                                openMobileEditor: false
                            })
                        }

                        onCreateChildPageRequested: function(title, blockIndex) {
                            if (!title || title === "") return
                            var newId = pageTree.createPage(blockEditor.pageId, {
                                selectAfterCreate: false,
                                initialTitle: title
                            })
                            if (!newId || newId === "") return
                            const created = DataStore && DataStore.getPage ? DataStore.getPage(newId) : null
                            const actualTitle = created && created.title ? created.title : title
                            blockEditor.setLinkAtIndex(blockIndex, newId, actualTitle)
                            if (GeneralPreferences.jumpToNewPageOnCreate) {
                                pageTree.selectPage(newId)
                            }
                        }

                        onCreateChildPageInlineRequested: function(title, blockIndex, replaceStart, replaceEnd) {
                            if (!title || title === "") return
                            var newId = pageTree.createPage(blockEditor.pageId, {
                                selectAfterCreate: false,
                                initialTitle: title
                            })
                            if (!newId || newId === "") return
                            const created = DataStore && DataStore.getPage ? DataStore.getPage(newId) : null
                            const actualTitle = created && created.title ? created.title : title
                            if (blockEditor && blockEditor.insertPageLinkAt) {
                                blockEditor.insertPageLinkAt(blockIndex, replaceStart, replaceEnd, newId, actualTitle)
                            }
                            if (GeneralPreferences.jumpToNewPageOnCreate) {
                                pageTree.selectPage(newId)
                            }
                        }

                        onCursorMoved: function(blockIndex, cursorPos) {
                            const pageId = blockEditor.pageId
                            if (root.localCursorPageId === pageId &&
                                root.localCursorBlockIndex === blockIndex &&
                                root.localCursorPos === cursorPos) {
                                return
                            }
                            root.localCursorPageId = pageId
                            root.localCursorBlockIndex = blockIndex
                            root.localCursorPos = cursorPos
                            if (blockIndex >= 0) {
                                root.scheduleCursorPersist(pageId, blockIndex, cursorPos)
                            }
                            presenceTimer.restart()
                        }

                        onContentSaved: function(pageId) {
                            if (root.debugSyncUi) console.log("SYNCUI: blockEditor contentSaved -> scheduleOutgoingSnapshot pageId=", pageId)
                            root.scheduleOutgoingSnapshot()
                        }
                    }

                    MarkdownEditor {
                        id: markdownEditor
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        enabled: root.databaseActive
                        pageTitle: currentPage ? root.displayPageTitle(currentPage.id, currentPage.title) : ""
                        availablePages: pageTree.getAllPages()
                        showRemoteCursor: root.bothAutoSyncEnabled
                        remoteCursors: appSyncController ? appSyncController.remoteCursors : []

                        onTitleEdited: function(newTitle) {
                            if (currentPage) {
                                currentPage.title = newTitle
                                root.previewPageTitleInTrees(currentPage.id, newTitle)
                                root.localTitlePreviewPageId = currentPage.id
                                root.localTitlePreviewValue = newTitle
                                if (root.debugSyncUi) {
                                    console.log("SYNCUI: titleEdited markdown pageId=", currentPage.id,
                                                "titlePreview=", newTitle)
                                }
                                presenceTimer.restart()
                            }
                        }

                        onTitleEditingFinished: function(pageId, newTitle) {
                            if (!pageId || pageId === "") return
                            root.commitPageTitleInTrees(pageId, newTitle)
                            root.localTitlePreviewPageId = ""
                            root.localTitlePreviewValue = ""
                            if (root.debugSyncUi) {
                                console.log("SYNCUI: titleEditingFinished markdown pageId=", pageId,
                                            "committedTitle=", newTitle)
                            }
                            presenceTimer.restart()
                        }

                        onCursorMoved: function(blockIndex, cursorPos) {
                            const pageId = markdownEditor.pageId
                            if (root.localCursorPageId === pageId &&
                                root.localCursorBlockIndex === blockIndex &&
                                root.localCursorPos === cursorPos) {
                                return
                            }
                            root.localCursorPageId = pageId
                            root.localCursorBlockIndex = blockIndex
                            root.localCursorPos = cursorPos
                            if (blockIndex >= 0) {
                                root.scheduleCursorPersist(pageId, blockIndex, cursorPos)
                            }
                            presenceTimer.restart()
                        }
                    }
                }

                Flow {
                    id: editorHeaderActions
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    ToolButton {
                        id: viewHistoryBackButton
                        text: "←"
                        enabled: root.databaseActive && root.currentPage !== null && root.canNavigateBackInHistory()
                        onClicked: root.navigateBackInHistory()
                        ToolTip.visible: hovered
                        ToolTip.text: "Back"
                    }

                    ToolButton {
                        id: viewHistoryForwardButton
                        text: "→"
                        enabled: root.databaseActive && root.currentPage !== null && root.canNavigateForwardInHistory()
                        onClicked: root.navigateForwardInHistory()
                        ToolTip.visible: hovered
                        ToolTip.text: "Forward"
                    }

                    ToolButton {
                        id: editorModeToggleButton
                        text: root.editorModeToggleLabel()
                        enabled: root.databaseActive && root.currentPage !== null
                        onClicked: root.switchEditorMode()
                    }
                }
            }
        }
    }
    
    // Dialogs
    SearchDialog {
        id: searchDialog
        
        onResultSelected: function(pageId, blockId, blockIndex) {
            const page = DataStore ? DataStore.getPage(pageId) : null
            const title = page && page.title ? page.title : "Untitled"
            if (root.debugSearchUi) {
                console.log("SEARCHUI: onResultSelected pageId=", pageId,
                            "blockId=", blockId || "",
                            "blockIndex=", blockIndex,
                            "resolvedTitle=", title,
                            "isMobile=", isMobile,
                            "editorMode=", root.editorMode)
            }
            root.pendingSearchBlockIndex = blockIndex
            root.pendingSearchBlockId = blockId || ""
            root.navigateToPage(pageId, {
                recordHistory: true,
                syncSelection: true,
                openMobileEditor: true
            })
            if (isMobile) {
                if (mobileStack.depth === 1) mobileStack.push(mobileEditorComponent)
            } else {
                scheduleLater(function() {
                    if (root.editorMode === 0 && blockEditor && blockEditor.focusSearchResult) {
                        blockEditor.focusSearchResult(blockId || "", blockIndex)
                    }
                    if (root.editorMode === 1 && markdownEditor && markdownEditor.focusSearchResult) {
                        markdownEditor.focusSearchResult(blockIndex)
                    }
                    root.pendingSearchBlockIndex = -1
                    root.pendingSearchBlockId = ""
                })
            }
        }
    }
    
    PairingDialog {
        id: pairingDialog
        externalSyncController: appSyncController
        onPairingSucceededApplied: function(workspaceName, peerHost, peerPort, peerDeviceName) {
            pendingPostPairPromotion = {
                workspaceName: workspaceName || "",
                peerHost: peerHost || "",
                peerPort: peerPort || 0,
                peerDeviceName: peerDeviceName || "",
                expiresAt: Date.now() + 15000
            }
            console.log("SYNCUI: pendingPostPairPromotion", JSON.stringify(pendingPostPairPromotion))
        }
        onAddViaHostnameRequested: {
            settingsDialog.open()
            settingsDialog.openDevicesTab()
            scheduleLater(function() { settingsDialog.openManualAddDialog() })
        }
    }

    property var pendingPairByHostname: null
    property var pendingPostPairPromotion: null
    property var pendingSyncConflicts: []
    property var blockedReconnectUntilByDeviceId: ({})
    property var repairPromptedUntilByDeviceId: ({})
    property var repairRejectedByDeviceId: ({})

    function rejectRepairUntilManual(deviceId) {
        const id = deviceId || ""
        if (id === "") return
        repairRejectedByDeviceId[id] = true
        blockedReconnectUntilByDeviceId[id] = Number.MAX_SAFE_INTEGER
        repairPromptedUntilByDeviceId[id] = Number.MAX_SAFE_INTEGER
        if (appSyncController && appSyncController.approvePeer) {
            appSyncController.approvePeer(id, false)
        }
    }

    function clearRepairRejection(deviceId) {
        const id = deviceId || ""
        if (id === "") return
        delete repairRejectedByDeviceId[id]
        delete blockedReconnectUntilByDeviceId[id]
        delete repairPromptedUntilByDeviceId[id]
    }

    function isRepairRejected(deviceId) {
        const id = deviceId || ""
        return id !== "" && !!repairRejectedByDeviceId[id]
    }

    function adoptPeerWorkspaceAndRepair(deviceId, workspaceName) {
        if (!appSyncController) return
        const id = deviceId || ""
        const resolvedWorkspace = workspaceName ? workspaceName.trim() : ""
        if (resolvedWorkspace === "") return
        if (id !== "") clearRepairRejection(id)
        if (appSyncController.stopSync) appSyncController.stopSync()
        if (appSyncController.setWorkspaceName) appSyncController.setWorkspaceName(resolvedWorkspace)
        if (appSyncController.startSync) appSyncController.startSync()
    }

    function hasPendingConflict(pageId) {
        if (!pageId || pageId === "") return false
        if (syncConflictDialog.visible &&
            syncConflictDialog.conflict &&
            syncConflictDialog.conflict.pageId === pageId) {
            return true
        }
        for (var i = 0; i < pendingSyncConflicts.length; i++) {
            var c = pendingSyncConflicts[i]
            if (c && c.pageId === pageId) return true
        }
        return false
    }

    function enqueueOutstandingConflicts() {
        if (!DataStore || !DataStore.getPageConflicts) return
        var conflicts = DataStore.getPageConflicts()
        if (!conflicts || conflicts.length === 0) return
        if (root.debugSyncUi) console.log("SYNCUI: enqueueOutstandingConflicts count=", conflicts.length)
        for (var i = 0; i < conflicts.length; i++) {
            var conflict = conflicts[i]
            if (!conflict || !conflict.pageId) continue
            if (hasPendingConflict(conflict.pageId)) continue
            if (root.debugSyncUi) console.log("SYNCUI: enqueue conflict pageId=", conflict.pageId)
            root.showSyncConflict(conflict)
        }
    }

    function showSyncConflict(conflict) {
        if (!conflict || !conflict.pageId) return
        var resolvedConflict = conflict
        if (DataStore && DataStore.getPageConflict) {
            var fullConflict = DataStore.getPageConflict(conflict.pageId)
            if (fullConflict && fullConflict.pageId) {
                resolvedConflict = fullConflict
            }
        }
        if (root.debugSyncUi) console.log("SYNCUI: showSyncConflict pageId=", conflict.pageId, "dialogVisible=", syncConflictDialog.visible)
        if (syncConflictDialog.visible) {
            pendingSyncConflicts.push(resolvedConflict)
            return
        }
        syncConflictDialog.conflict = resolvedConflict
        syncConflictDialog.open()
    }

    readonly property bool bothAutoSyncEnabled: SyncPreferences.autoSyncEnabled &&
                                               appSyncController &&
                                               appSyncController.remoteAutoSyncEnabled

    SyncConflictDialog {
        id: syncConflictDialog
        parent: Overlay.overlay

        onClosed: {
            if (pendingSyncConflicts.length <= 0) return
            var next = pendingSyncConflicts.shift()
            if (next) {
                syncConflictDialog.conflict = next
                syncConflictDialog.open()
            }
        }
    }
    
    PagePickerDialog {
        id: pagePickerDialog
        parent: Overlay.overlay
        visible: false

        property var _targetEditor: null

        onPageSelected: function(pageId, pageTitle) {
            if (_targetEditor) {
                _targetEditor.setLinkTarget(pageId, pageTitle)
            }
        }
    }
    
    SettingsDialog {
        id: settingsDialog
        syncController: appSyncController
        
        onPairDeviceRequested: {
            pairingDialog.open()
        }

        onManualDeviceAddRequested: function(host, port, deviceId, deviceName) {
            if (!appSyncController) return
            const h = host ? host.trim() : ""
            const p = port && port > 0 ? port : 47888
            if (h === "") return
            clearRepairRejection(deviceId)
            console.log("SYNCUI: manual add requested host=", h, "port=", p)
            pendingPairByHostname = {
                host: h,
                port: p,
                startedAt: Date.now(),
                peerDeviceId: deviceId ? deviceId : "",
                peerDeviceName: deviceName ? deviceName : ""
            }
            if (appSyncController.pairToHostWithPort) {
                appSyncController.pairToHostWithPort(h, p)
            } else {
                appSyncController.connectToHostWithPort(h, p)
            }
        }
    }

    Dialog {
        id: repairRequiredDialog
        parent: Overlay.overlay
        modal: true
        title: "Re-pair Required"
        standardButtons: Dialog.NoButton

        property string pairedDeviceId: ""
        property string details: ""
        property bool canRemovePairing: false
        property string suggestedWorkspaceName: ""

        onClosed: {
            pairedDeviceId = ""
            details = ""
            canRemovePairing = false
            suggestedWorkspaceName = ""
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: Item {
            implicitWidth: 460
            implicitHeight: Math.min(root.height * 0.75, 380)

            ColumnLayout {
                id: contentLayout
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium

                ScrollView {
                    id: repairDetailsScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    Text {
                        width: repairDetailsScroll.availableWidth
                        text: repairRequiredDialog.details !== "" ? repairRequiredDialog.details
                                                              : "This device and the peer are not in the same workspace or the peer was reset. Re-pairing is required."
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        wrapMode: Text.Wrap
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingSmall

                    Button {
                        text: "Open Devices"
                        onClicked: {
                            clearRepairRejection(repairRequiredDialog.pairedDeviceId)
                            if (settingsDialog) {
                                settingsDialog.open()
                                if (settingsDialog.openDevicesTab) settingsDialog.openDevicesTab()
                            }
                            repairRequiredDialog.close()
                        }
                    }

                    Button {
                        text: "Remove Pairing"
                        visible: repairRequiredDialog.canRemovePairing && DataStore && repairRequiredDialog.pairedDeviceId !== ""
                        onClicked: {
                            clearRepairRejection(repairRequiredDialog.pairedDeviceId)
                            if (DataStore && repairRequiredDialog.pairedDeviceId !== "") {
                                DataStore.removePairedDevice(repairRequiredDialog.pairedDeviceId)
                            }
                            repairRequiredDialog.close()
                        }
                    }

                    Button {
                        text: "Use Peer Workspace"
                        visible: repairRequiredDialog.suggestedWorkspaceName !== ""
                        onClicked: {
                            adoptPeerWorkspaceAndRepair(
                                repairRequiredDialog.pairedDeviceId,
                                repairRequiredDialog.suggestedWorkspaceName
                            )
                            repairRequiredDialog.close()
                        }
                    }

                    Button {
                        text: "Close"
                        onClicked: {
                            rejectRepairUntilManual(repairRequiredDialog.pairedDeviceId)
                            repairRequiredDialog.close()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: incomingPairDialog
        parent: Overlay.overlay
        modal: true
        title: "Allow Sync Connection?"
        standardButtons: Dialog.NoButton

        property string deviceId: ""
        property string deviceName: ""
        property string host: ""
        property int port: 0

        onClosed: {
            deviceId = ""
            deviceName = ""
            host = ""
            port = 0
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: Item {
            implicitWidth: 360
            implicitHeight: contentLayout.implicitHeight + ThemeManager.spacingMedium * 2

            ColumnLayout {
                id: hostnameContentLayout
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium

                Text {
                    Layout.fillWidth: true
                    text: incomingPairDialog.deviceName
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeLarge
                    font.weight: Font.Medium
                    wrapMode: Text.Wrap
                }

                Text {
                    Layout.fillWidth: true
                    text: (incomingPairDialog.host && incomingPairDialog.host !== "" && incomingPairDialog.port > 0)
                        ? ("Endpoint: " + incomingPairDialog.host + ":" + incomingPairDialog.port)
                        : "Endpoint: unknown"
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                Text {
                    Layout.fillWidth: true
                    text: "This device is requesting to sync with your workspace."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingSmall

                    Button {
                        Layout.fillWidth: true
                        text: "Reject"
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
                            border.width: 1
                            border.color: ThemeManager.border
                        }
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            if (appSyncController && incomingPairDialog.deviceId !== "") {
                                rejectRepairUntilManual(incomingPairDialog.deviceId)
                                appSyncController.approvePeer(incomingPairDialog.deviceId, false)
                            }
                            incomingPairDialog.close()
                        }
                    }

                    Button {
                        Layout.fillWidth: true
                        text: "Allow"
                        background: Rectangle {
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
                        onClicked: {
                            const id = incomingPairDialog.deviceId
                            if (DataStore && id !== "") {
                                const name = incomingPairDialog.deviceName && incomingPairDialog.deviceName !== ""
                                    ? incomingPairDialog.deviceName
                                    : "Paired device"
                                const ws = appSyncController ? appSyncController.workspaceId : ""
                                if (ws && ws !== "") {
                                    DataStore.savePairedDevice(id, name, ws)
                                }
                                if (incomingPairDialog.host && incomingPairDialog.host !== "" && incomingPairDialog.port > 0) {
                                    DataStore.updatePairedDeviceEndpoint(id, incomingPairDialog.host, incomingPairDialog.port)
                                }
                            }
                            if (appSyncController && id !== "") {
                                appSyncController.approvePeer(id, true)
                            }
                            incomingPairDialog.close()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: incomingHostnamePairDialog
        parent: Overlay.overlay
        modal: true
        title: "Allow Pairing?"
        standardButtons: Dialog.NoButton

        property string deviceId: ""
        property string deviceName: ""
        property string host: ""
        property int port: 0
        property string workspaceId: ""

        onClosed: {
            deviceId = ""
            deviceName = ""
            host = ""
            port = 0
            workspaceId = ""
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: Item {
            implicitWidth: 380
            implicitHeight: contentLayout.implicitHeight + ThemeManager.spacingMedium * 2

            ColumnLayout {
                id: pairingContentLayout
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium

                Text {
                    Layout.fillWidth: true
                    text: incomingHostnamePairDialog.deviceName
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeLarge
                    font.weight: Font.Medium
                    wrapMode: Text.Wrap
                }

                Text {
                    Layout.fillWidth: true
                    text: (incomingHostnamePairDialog.host && incomingHostnamePairDialog.host !== "" && incomingHostnamePairDialog.port > 0)
                        ? ("Endpoint: " + incomingHostnamePairDialog.host + ":" + incomingHostnamePairDialog.port)
                        : "Endpoint: unknown"
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                Text {
                    Layout.fillWidth: true
                    text: incomingHostnamePairDialog.workspaceId && incomingHostnamePairDialog.workspaceId !== ""
                        ? ("Workspace: " + incomingHostnamePairDialog.workspaceId)
                        : "Workspace: unknown"
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                    wrapMode: Text.Wrap
                }

                Text {
                    Layout.fillWidth: true
                    text: "This will pair this device into the requested workspace."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingSmall

                    Button {
                        Layout.fillWidth: true
                        text: "Reject"
                        onClicked: {
                            const id = incomingHostnamePairDialog.deviceId
                            const ws = incomingHostnamePairDialog.workspaceId
                            rejectRepairUntilManual(id)
                            if (appSyncController && id !== "" && ws !== "" && appSyncController.sendPairingResponse) {
                                appSyncController.sendPairingResponse(id, false, "Rejected", ws)
                            }
                            incomingHostnamePairDialog.close()
                        }
                    }

                    Button {
                        Layout.fillWidth: true
                        text: "Allow"
                        onClicked: {
                            const id = incomingHostnamePairDialog.deviceId
                            const ws = incomingHostnamePairDialog.workspaceId
                            if (appSyncController && id !== "" && ws !== "" && appSyncController.sendPairingResponse) {
                                appSyncController.sendPairingResponse(id, true, "", ws)
                            }

                            // Persist pairing and switch to the new workspace.
                            if (DataStore && id !== "" && ws !== "") {
                                const name = incomingHostnamePairDialog.deviceName && incomingHostnamePairDialog.deviceName !== ""
                                    ? incomingHostnamePairDialog.deviceName
                                    : "Paired device"
                                DataStore.savePairedDevice(id, name, ws)
                                if (incomingHostnamePairDialog.host && incomingHostnamePairDialog.host !== "" && incomingHostnamePairDialog.port > 0) {
                                    DataStore.updatePairedDeviceEndpoint(id, incomingHostnamePairDialog.host, incomingHostnamePairDialog.port)
                                }
                            }
                            if (appSyncController && id !== "") {
                                appSyncController.approvePeer(id, true)
                            }

                            if (appSyncController && ws !== "") {
                                if (appSyncController.stopSync) appSyncController.stopSync()
                                if (appSyncController.configure) {
                                    appSyncController.configure(ws, "Zinc Device")
                                }
                                if (appSyncController.startSync) appSyncController.startSync()
                            }

                            incomingHostnamePairDialog.close()
                        }
                    }
                }
            }
        }
    }

    // UUID generator
    function generateUuid() {
        function s4() {
            return Math.floor((1 + Math.random()) * 0x10000).toString(16).substring(1)
        }
        return s4() + s4() + '-' + s4() + '-' + s4() + '-' + s4() + '-' + s4() + s4() + s4()
    }
    
    // Initial page (desktop only)
    Component.onCompleted: {
        if (root.debugUi) {
            console.log("DEBUG_UI: Main startup",
                        "isMobile=", root.isMobile,
                        "syncDisabled=", root.syncDisabled,
                        "args=", Qt.application.arguments.join(" "))
        }
        root.logWindowGeometryStartupState()
        root.restoreWindowGeometry()
        if (DataStore) {
            DataStore.initialize()
        }
        if (DataStore && DataStore.editorMode) {
            root.editorMode = DataStore.editorMode()
        }
        if (!syncDisabled) {
            tryStartSync()
        }
        if (isMobile && DataStore) {
            root.mobilePagesList = DataStore.getAllPages()
        }
        // Pages are loaded by PageTree's Component.onCompleted
        if (!isMobile) {
            scheduleLater(root.applyStartupPageDesktop)
        }
        // Mobile list is updated via pagesChanged signal
        if (isMobile) {
            scheduleLater(root.applyStartupPageMobile)
        }
        scheduleLater(root.enqueueOutstandingConflicts)
    }

    Connections {
        target: GeneralPreferences

        function onRememberWindowPositionOnStartupChanged() {
            if (root.debugWindowGeometry) {
                console.log("WINDOW_GEOMETRY: preference changed rememberWindowPositionOnStartup=",
                            GeneralPreferences.rememberWindowPositionOnStartup)
            }
            if (!GeneralPreferences.rememberWindowPositionOnStartup) return
            root.persistWindowGeometry()
        }
    }

    Timer {
        id: cursorPersistTimer
        interval: 250
        repeat: false
        onTriggered: {
            const payload = root.pendingCursorPersist
            root.pendingCursorPersist = null
            if (!payload || !DataStore) return
            if (!DataStore.setLastViewedCursor) return
            if (!payload.pageId || payload.pageId === "") return
            DataStore.setLastViewedCursor(payload.pageId, payload.blockIndex, payload.cursorPos)
        }
    }

    function scheduleCursorPersist(pageId, blockIndex, cursorPos) {
        if (!DataStore || !DataStore.setLastViewedCursor) return
        if (!pageId || pageId === "") return
        root.pendingCursorPersist = { pageId: pageId, blockIndex: blockIndex, cursorPos: cursorPos }
        cursorPersistTimer.restart()
    }

    function applyPendingStartupFocusIfAny(editor, pageId) {
        const hint = root.pendingStartupCursorHint
        if (!hint) return
        if (!hint.pageId || hint.pageId !== pageId) return
        root.pendingStartupCursorHint = null
        if (!editor) return
        const idx = Math.max(0, hint.blockIndex === undefined ? 0 : hint.blockIndex)
        const pos = Math.max(0, hint.cursorPos === undefined ? 0 : hint.cursorPos)
        if (editor.focusBlockAtDeferred) {
            editor.focusBlockAtDeferred(idx, pos)
            return
        }
        if (editor.focusBlockAt) {
            editor.focusBlockAt(idx, pos)
        }
    }

    function persistEditorMode(mode) {
        root.editorMode = mode === 1 ? 1 : 0
        if (DataStore && DataStore.setEditorMode) {
            DataStore.setEditorMode(root.editorMode)
        }
    }

    function editorModeToggleLabel() {
        return root.editorMode === 1 ? "Hybrid" : "Markdown"
    }

    function switchEditorMode() {
        const pageId = root.currentPage ? root.currentPage.id : ""
        if (root.editorMode === 0) {
            if (blockEditor && blockEditor.flushIfDirty) blockEditor.flushIfDirty()
            persistEditorMode(1)
            if (pageId && markdownEditor && markdownEditor.loadPage) {
                markdownEditor.loadPage(pageId)
                scheduleLater(() => markdownEditor.focusContent && markdownEditor.focusContent())
            }
            return
        }

        if (markdownEditor && markdownEditor.saveBlocks) markdownEditor.saveBlocks()
        persistEditorMode(0)
        if (pageId && blockEditor && blockEditor.loadPage) {
            blockEditor.loadPage(pageId)
            scheduleLater(() => root.applyPendingStartupFocusIfAny(blockEditor, pageId))
        }
    }

    function loadCurrentPageInActiveEditor(pageId) {
        if (!pageId || pageId === "") return
        if (root.debugSearchUi) {
            console.log("SEARCHUI: loadCurrentPageInActiveEditor pageId=", pageId, "editorMode=", root.editorMode)
        }
        if (root.editorMode === 1) {
            if (markdownEditor && markdownEditor.loadPage) {
                markdownEditor.loadPage(pageId)
                if (root.debugSearchUi) {
                    console.log("SEARCHUI: markdownEditor.loadPage done pageId=", pageId)
                }
                scheduleLater(() => markdownEditor.focusContent && markdownEditor.focusContent())
            }
            return
        }
        if (blockEditor && blockEditor.loadPage) {
            blockEditor.loadPage(pageId)
            if (root.debugSearchUi) {
                console.log("SEARCHUI: blockEditor.loadPage done pageId=", pageId)
            }
            scheduleLater(() => root.applyPendingStartupFocusIfAny(blockEditor, pageId))
        }
    }

    function previewPageTitleInTrees(pageId, newTitle) {
        if (!pageId || pageId === "") return
        if (pageTree && pageTree.updatePageTitlePreview) {
            pageTree.updatePageTitlePreview(pageId, newTitle)
        }
        if (typeof mobilePageTree !== "undefined" && mobilePageTree && mobilePageTree.updatePageTitlePreview) {
            mobilePageTree.updatePageTitlePreview(pageId, newTitle)
        }
    }

    function remoteTitlePreviewForPage(pageId) {
        if (!pageId || pageId === "" || !appSyncController) return ""
        const cursors = appSyncController.remoteCursors || []
        for (let i = 0; i < cursors.length; i++) {
            const c = cursors[i] || {}
            if ((c.pageId || "") !== pageId) continue
            const preview = c.titlePreview || ""
            if (preview !== "") return preview
        }
        return ""
    }

    function displayPageTitle(pageId, fallbackTitle) {
        const preview = root.remoteTitlePreviewForPage(pageId)
        return preview !== "" ? preview : (fallbackTitle || "")
    }

    function commitPageTitleInTrees(pageId, newTitle) {
        if (!pageId || pageId === "") return
        if (pageTree && pageTree.updatePageTitle) {
            pageTree.updatePageTitle(pageId, newTitle)
            return
        }
        if (typeof mobilePageTree !== "undefined" && mobilePageTree && mobilePageTree.updatePageTitle) {
            mobilePageTree.updatePageTitle(pageId, newTitle)
        }
    }

    function normalizedViewHistoryDepth() {
        const raw = GeneralPreferences && GeneralPreferences.viewHistoryDepth
            ? GeneralPreferences.viewHistoryDepth
            : 50
        const parsed = parseInt(raw, 10)
        if (isNaN(parsed)) return 50
        return Math.max(1, Math.min(200, parsed))
    }

    function trimHistoryStack(stack) {
        const source = stack || []
        const depth = root.normalizedViewHistoryDepth()
        return source.length <= depth ? source : source.slice(source.length - depth)
    }

    function pageById(pageId) {
        if (!DataStore || !pageId || pageId === "") return null
        return DataStore.getPage ? DataStore.getPage(pageId) : null
    }

    function pageExists(pageId) {
        return !!root.pageById(pageId)
    }

    function sanitizedHistoryStack(stack) {
        const source = stack || []
        const seen = ({})
        const out = []
        for (let i = 0; i < source.length; i++) {
            const id = source[i] || ""
            if (!id || id === "" || seen[id]) continue
            if (!root.pageExists(id)) continue
            seen[id] = true
            out.push(id)
        }
        return root.trimHistoryStack(out)
    }

    function pruneViewHistoryStacks() {
        root.viewBackHistory = root.sanitizedHistoryStack(root.viewBackHistory)
        root.viewForwardHistory = root.sanitizedHistoryStack(root.viewForwardHistory)
    }

    function pushCurrentPageToBackHistoryFor(targetPageId) {
        const currentId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        if (!currentId || currentId === "" || currentId === targetPageId) return
        const withoutCurrent = (root.viewBackHistory || []).filter(function(id) { return id !== currentId })
        root.viewBackHistory = root.trimHistoryStack(withoutCurrent.concat([currentId]))
    }

    function canNavigateBackInHistory() {
        return (root.viewBackHistory || []).length > 0
    }

    function canNavigateForwardInHistory() {
        return (root.viewForwardHistory || []).length > 0
    }

    function navigateToPage(pageId, options) {
        const id = pageId || ""
        if (!id || id === "") return false
        const page = root.pageById(id)
        if (!page) return false

        const opts = options || ({})
        const recordHistory = !("recordHistory" in opts) || !!opts.recordHistory
        const shouldSyncSelection = !("syncSelection" in opts) || !!opts.syncSelection
        const shouldOpenMobileEditor = !("openMobileEditor" in opts) || !!opts.openMobileEditor

        if (recordHistory) {
            root.pushCurrentPageToBackHistoryFor(id)
            root.viewForwardHistory = []
        }

        const title = page.title ? page.title : "Untitled"
        if (DataStore && DataStore.setLastViewedPageId) {
            DataStore.setLastViewedPageId(id)
        }
        root.currentPage = { id: id, title: title }

        if (shouldSyncSelection) {
            if (pageTree) pageTree.selectedPageId = id
            if (typeof mobilePageTree !== "undefined" && mobilePageTree) mobilePageTree.selectedPageId = id
        }

        if (isMobile) {
            if (shouldOpenMobileEditor && mobileStack.depth === 1) {
                mobileStack.push(mobileEditorComponent)
            }
            if (mobileBlockEditor && mobileBlockEditor.loadPage) {
                mobileBlockEditor.loadPage(id)
            }
        } else {
            root.loadCurrentPageInActiveEditor(id)
        }
        return true
    }

    function navigateBackInHistory() {
        if (!root.canNavigateBackInHistory()) return
        const source = root.viewBackHistory || []
        const targetId = source[source.length - 1] || ""
        if (!targetId || targetId === "") return
        const currentId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        root.viewBackHistory = source.slice(0, source.length - 1)
        if (currentId && currentId !== "") {
            const withoutCurrent = (root.viewForwardHistory || []).filter(function(id) { return id !== currentId })
            root.viewForwardHistory = root.trimHistoryStack(withoutCurrent.concat([currentId]))
        }
        if (!root.navigateToPage(targetId, { recordHistory: false })) {
            root.pruneViewHistoryStacks()
        }
    }

    function navigateForwardInHistory() {
        if (!root.canNavigateForwardInHistory()) return
        const source = root.viewForwardHistory || []
        const targetId = source[source.length - 1] || ""
        if (!targetId || targetId === "") return
        const currentId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        root.viewForwardHistory = source.slice(0, source.length - 1)
        if (currentId && currentId !== "") {
            const withoutCurrent = (root.viewBackHistory || []).filter(function(id) { return id !== currentId })
            root.viewBackHistory = root.trimHistoryStack(withoutCurrent.concat([currentId]))
        }
        if (!root.navigateToPage(targetId, { recordHistory: false })) {
            root.pruneViewHistoryStacks()
        }
    }

    function resolveHistoryReplacementAfterRemoval(removedPageId) {
        root.pruneViewHistoryStacks()
        const removedId = removedPageId || ""
        const back = (root.viewBackHistory || []).filter(function(id) { return id !== removedId })
        const forward = (root.viewForwardHistory || []).filter(function(id) { return id !== removedId })
        root.viewBackHistory = back
        root.viewForwardHistory = forward
        if (back.length > 0) {
            const targetId = back[back.length - 1] || ""
            root.viewBackHistory = back.slice(0, back.length - 1)
            if (targetId && targetId !== "") {
                return root.pageById(targetId)
            }
        }
        return null
    }

    function applyStartupPageDesktop() {
        if (startupPageAppliedDesktop || isMobile) return
        const pages = pageTree ? pageTree.getAllPages() : []
        if (!pages || pages.length === 0) return
        startupPageAppliedDesktop = true
        const startupId = DataStore ? DataStore.resolveStartupPageId(pages) : ""
        if (DataStore && DataStore.resolveStartupCursorHint) {
            root.pendingStartupCursorHint = DataStore.resolveStartupCursorHint(startupId)
        }
        if (pageTree) {
            pageTree.ensureInitialPage(startupId)
        }
    }

    function applyStartupPageMobile() {
        if (startupPageAppliedMobile || !isMobile) return
        if (!DataStore) return
        const pages = DataStore.getAllPages()
        if (!pages || pages.length === 0) return
        const startupId = DataStore.resolveStartupPageId(pages)
        if (!startupId || startupId === "") return
        if (DataStore.resolveStartupCursorHint) {
            root.pendingStartupCursorHint = DataStore.resolveStartupCursorHint(startupId)
        }
        startupPageAppliedMobile = true
        root.navigateToPage(startupId, {
            recordHistory: false,
            syncSelection: true,
            openMobileEditor: true
        })
    }

    function resolveExistingPageAfterRemoval() {
        if (!DataStore) return null
        const removedPageId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        const historyCandidate = root.resolveHistoryReplacementAfterRemoval(removedPageId)
        if (historyCandidate && historyCandidate.pageId) {
            return {
                id: historyCandidate.pageId,
                title: historyCandidate.title || "Untitled"
            }
        }
        const pages = DataStore.getAllPages()
        if (!pages || pages.length === 0) return null
        const startupId = DataStore.resolveStartupPageId ? DataStore.resolveStartupPageId(pages) : ""
        const fallbackId = startupId && startupId !== "" ? startupId : (pages[0].pageId || "")
        if (!fallbackId || fallbackId === "") return null
        const page = DataStore.getPage ? DataStore.getPage(fallbackId) : null
        return {
            id: fallbackId,
            title: page && page.title ? page.title : "Untitled"
        }
    }

    Connections {
        target: DataStore

        function onDatabasePathChanged() {
            root.resetSyncSessionState()
        }

        function onSchemaVersionChanged() {
            root.resetSyncSessionState()
        }

        function onPagesChanged() {
            const t0 = root.debugSyncUi ? Date.now() : 0
            root.pruneViewHistoryStacks()
            if (root.currentPage && root.currentPage.id && root.currentPage.id !== "") {
                const refreshed = DataStore ? DataStore.getPage(root.currentPage.id) : null
                if (refreshed && refreshed.title !== undefined && refreshed.title !== root.currentPage.title) {
                    root.currentPage = { id: root.currentPage.id, title: refreshed.title || "Untitled" }
                } else if (!refreshed) {
                    const replacement = root.resolveExistingPageAfterRemoval()
                    const replacementId = replacement && replacement.id ? replacement.id : ""
                    if (replacementId !== "") {
                        root.navigateToPage(replacementId, {
                            recordHistory: false,
                            syncSelection: true,
                            openMobileEditor: false
                        })
                    } else {
                        root.currentPage = null
                        if (pageTree) pageTree.selectedPageId = ""
                        if (typeof mobilePageTree !== "undefined" && mobilePageTree) mobilePageTree.selectedPageId = ""
                        if (!isMobile) {
                            if (blockEditor && blockEditor.clearPage) blockEditor.clearPage()
                            if (markdownEditor && markdownEditor.clearPage) markdownEditor.clearPage()
                        }
                    }
                }
            }
            if (isMobile) {
                scheduleLater(function() {
                    const t1 = root.debugSyncUi ? Date.now() : 0
                    root.mobilePagesList = DataStore.getAllPages()
                    if (root.debugSyncUi && t1 > 0) {
                        console.log("SYNC_PROFILE: onPagesChanged getAllPages_ms=", Date.now() - t1)
                    }
                })
            }
            if (root.debugSyncUi && t0 > 0) {
                console.log("SYNC_PROFILE: onPagesChanged total_ms=", Date.now() - t0)
            }
            if (!root.shouldScheduleLiveSnapshot()) {
                if (root.debugSyncUi) console.log("SYNCUI: onPagesChanged suppressed")
                return
            }
            root.scheduleOutgoingSnapshot()
        }

        function onPageConflictDetected(conflict) {
            root.showSyncConflict(conflict)
        }

        function onPageConflictsChanged() {
            if (!DataStore || !DataStore.hasPageConflict) return
            if (syncConflictDialog.visible &&
                syncConflictDialog.pageId &&
                syncConflictDialog.pageId !== "" &&
                !DataStore.hasPageConflict(syncConflictDialog.pageId)) {
                syncConflictDialog.close()
            }
            root.enqueueOutstandingConflicts()
        }
    }

    Connections {
        target: DataStore

        function onAttachmentsChanged() {
            if (!root.shouldScheduleLiveSnapshot()) {
                if (root.debugSyncUi) console.log("SYNCUI: onAttachmentsChanged suppressed")
                return
            }
            root.scheduleOutgoingSnapshot()
        }

        function onNotebooksChanged() {
            if (!root.shouldScheduleLiveSnapshot()) {
                if (root.debugSyncUi) console.log("SYNCUI: onNotebooksChanged suppressed")
                return
            }
            root.scheduleOutgoingSnapshot()
        }
    }

    Connections {
        target: appSyncController

        function onPeerDiscovered(deviceId, deviceName, workspaceId, host, port) {
            if (!DataStore) return
            if (!deviceId || !workspaceId) return
            const pendingPromotion = pendingPostPairPromotion
            if (pendingPromotion) {
                if (pendingPromotion.expiresAt && Date.now() > pendingPromotion.expiresAt) {
                    pendingPostPairPromotion = null
                } else if (workspaceId === pendingPromotion.workspaceName &&
                           host && host !== "" &&
                           host === pendingPromotion.peerHost &&
                           port && port > 0) {
                    const resolvedName = deviceName && deviceName !== ""
                        ? deviceName
                        : (pendingPromotion.peerDeviceName && pendingPromotion.peerDeviceName !== ""
                            ? pendingPromotion.peerDeviceName
                            : "Paired device")
                    DataStore.savePairedDevice(deviceId, resolvedName, workspaceId)
                    DataStore.updatePairedDeviceEndpoint(deviceId, host, port)
                    if (appSyncController && appSyncController.approvePeer) {
                        appSyncController.approvePeer(deviceId, true)
                    }
                    if (appSyncController && appSyncController.connectToPeer) {
                        appSyncController.connectToPeer(deviceId, host, port)
                    }
                    console.log("SYNCUI: promoted post-pair live peer", deviceId, resolvedName, workspaceId, host, port)
                    pendingPostPairPromotion = null
                }
            }
            if (deviceName && deviceName !== "") {
                DataStore.setPairedDeviceName(deviceId, deviceName)
            }
            if (host && host !== "" && port && port > 0) {
                DataStore.updatePairedDeviceEndpoint(deviceId, host, port)
            }
        }

        function onPairingRequestReceived(deviceId, deviceName, host, port, workspaceId) {
            console.log("SYNCUI: pairingRequestReceived", deviceId, deviceName, host, port, workspaceId)
            if (pairingDialog && pairingDialog.visible) {
                console.log("SYNCUI: pairingRequestReceived suppressed while pairing dialog is active")
                return
            }
            if (isRepairRejected(deviceId)) {
                if (appSyncController && deviceId && workspaceId && appSyncController.sendPairingResponse) {
                    appSyncController.sendPairingResponse(deviceId, false, "Repair was rejected on this device", workspaceId)
                }
                return
            }
            incomingHostnamePairDialog.deviceId = deviceId || ""
            incomingHostnamePairDialog.deviceName = deviceName || "Unknown device"
            incomingHostnamePairDialog.host = host || ""
            incomingHostnamePairDialog.port = port || 0
            incomingHostnamePairDialog.workspaceId = workspaceId || ""
            incomingHostnamePairDialog.open()
        }

        function onPairingResponseReceived(deviceId, accepted, reason, workspaceId) {
            console.log("SYNCUI: pairingResponseReceived", deviceId, accepted, reason, workspaceId)
            const pending = pendingPairByHostname
            if (!pending) return
            if (!DataStore || !appSyncController) return
            if (!deviceId || deviceId === "") return
            if (!accepted) {
                pendingPairByHostname = null
                return
            }
            const ws = appSyncController.workspaceId
            if (!ws || ws === "") {
                pendingPairByHostname = null
                return
            }
            // Save paired device using our current workspace id.
            const name = pending.peerDeviceName && pending.peerDeviceName !== ""
                ? pending.peerDeviceName
                : "Paired device"
            DataStore.savePairedDevice(deviceId, name, ws)
            if (DataStore.setPairedDevicePreferredEndpoint) {
                DataStore.setPairedDevicePreferredEndpoint(deviceId, pending.host, pending.port)
            } else {
                DataStore.updatePairedDeviceEndpoint(deviceId, pending.host, pending.port)
            }
            appSyncController.approvePeer(deviceId, true)
            pendingPairByHostname = null
        }

        function onPeerHelloReceived(deviceId, deviceName, workspaceName, host, port) {
            console.log("SYNCUI: peerHelloReceived", deviceId, deviceName, workspaceName, host, port)
            if (DataStore && deviceId && deviceId !== "" && deviceName && deviceName !== "") {
                DataStore.setPairedDeviceName(deviceId, deviceName)
            }
            if (DataStore && deviceId && deviceId !== "" && host && host !== "" && port && port > 0) {
                DataStore.updatePairedDeviceEndpoint(deviceId, host, port)
            }
            const pending = pendingPairByHostname
            if (!pending) return
            if (!pending.peerDeviceId || pending.peerDeviceId === "") {
                pendingPairByHostname = {
                    host: pending.host,
                    port: pending.port,
                    startedAt: pending.startedAt,
                    peerDeviceId: deviceId || "",
                    peerDeviceName: deviceName || ""
                }
            }
        }

        function onPeerIdentityMismatch(expectedDeviceId, actualDeviceId, deviceName, host, port) {
            console.log("SYNCUI: peerIdentityMismatch expected=", expectedDeviceId,
                        "actual=", actualDeviceId, deviceName, host, port)
            if (!expectedDeviceId || expectedDeviceId === "") return
            if (isRepairRejected(expectedDeviceId)) return
            // Avoid hot-looping reconnect attempts when a device was reinstalled/reset (device_id changed).
            blockedReconnectUntilByDeviceId[expectedDeviceId] = Date.now() + 60000

            const promptedUntil = repairPromptedUntilByDeviceId[expectedDeviceId]
            if (promptedUntil && Date.now() < promptedUntil) return
            repairPromptedUntilByDeviceId[expectedDeviceId] = Date.now() + 60000

            repairRequiredDialog.pairedDeviceId = expectedDeviceId
            repairRequiredDialog.canRemovePairing = true
            repairRequiredDialog.suggestedWorkspaceName = ""
            repairRequiredDialog.details =
                "This paired device was reset/reinstalled.\n\n" +
                "Expected deviceId: " + expectedDeviceId + "\n" +
                "Actual deviceId: " + (actualDeviceId || "unknown") + "\n" +
                "Endpoint: " + (host || "unknown") + ":" + (port || 0) + "\n\n" +
                "Remove the old pairing and pair again."
            repairRequiredDialog.open()
        }

        function onPeerWorkspaceMismatch(deviceId, remoteWorkspaceId, localWorkspaceId, deviceName, host, port) {
            console.log("SYNCUI: peerWorkspaceMismatch", deviceId, remoteWorkspaceId, localWorkspaceId, deviceName, host, port)
            if (pairingDialog && pairingDialog.visible) {
                console.log("SYNCUI: peerWorkspaceMismatch suppressed while pairing dialog is active")
                return
            }
            if (!deviceId || deviceId === "") return
            if (isRepairRejected(deviceId)) return
            blockedReconnectUntilByDeviceId[deviceId] = Date.now() + 60000

            const promptedUntil = repairPromptedUntilByDeviceId[deviceId]
            if (promptedUntil && Date.now() < promptedUntil) return
            repairPromptedUntilByDeviceId[deviceId] = Date.now() + 60000

            repairRequiredDialog.pairedDeviceId = deviceId
            repairRequiredDialog.canRemovePairing = true
            repairRequiredDialog.suggestedWorkspaceName = remoteWorkspaceId || ""
            repairRequiredDialog.details =
                "This device is not in the same workspace as the peer.\n\n" +
                "Peer: " + deviceId + (deviceName ? (" (" + deviceName + ")") : "") + "\n" +
                "Peer workspace: " + (remoteWorkspaceId || "unknown") + "\n" +
                "This workspace: " + (localWorkspaceId || "unknown") + "\n" +
                "Endpoint: " + (host || "unknown") + ":" + (port || 0) + "\n\n" +
                "Re-pair the devices to get back into the same workspace."
            repairRequiredDialog.open()
        }

        function onPeerApprovalRequired(deviceId, deviceName, host, port) {
            console.log("SYNCUI: peerApprovalRequired", deviceId, deviceName, host, port)
            if (pairingDialog && pairingDialog.visible) {
                console.log("SYNCUI: peerApprovalRequired suppressed while pairing dialog is active")
                return
            }
            if (!appSyncController) return
            const id = deviceId || ""
            if (id === "") return
            if (isRepairRejected(id)) {
                appSyncController.approvePeer(id, false)
                return
            }

            function alreadyPaired() {
                if (!DataStore) return false
                const devices = DataStore.getPairedDevices() || []
                for (let i = 0; i < devices.length; i++) {
                    const d = devices[i] || {}
                    if (d.deviceId === id) return true
                }
                return false
            }

            if (alreadyPaired()) {
                if (DataStore && host && host !== "" && port && port > 0) {
                    DataStore.updatePairedDeviceEndpoint(id, host, port)
                }
                appSyncController.approvePeer(id, true)
                return
            }

            incomingPairDialog.deviceId = id
            incomingPairDialog.deviceName = deviceName || "Unknown device"
            incomingPairDialog.host = host || ""
            incomingPairDialog.port = port || 0
            incomingPairDialog.open()
        }

        function onPeerConnected(deviceId) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            const id = deviceId || ""
            const nowMs = Date.now()
            const lastFullSnapshotAt = id !== "" && root.fullSnapshotSentAtByDeviceId[id]
                ? root.fullSnapshotSentAtByDeviceId[id]
                : 0
            const withinDeltaWindow = id !== "" && lastFullSnapshotAt > 0 &&
                (nowMs - lastFullSnapshotAt) < root.fullSnapshotReconnectIntervalMs
            if (withinDeltaWindow) {
                // Recent reconnect: send a delta (only pages changed since last sync).
                root.sendLocalSnapshotCoalesced(false, "peer-connected-delta")
                return
            }
            // First connect or reconnect after the delta window: use manifest exchange so we
            // only send pages the peer is actually missing or has stale.
            if (id !== "") {
                root.fullSnapshotSentAtByDeviceId[id] = nowMs
            }
            pagesCursorAt = ""
            pagesCursorId = ""
            deletedPagesCursorAt = ""
            deletedPagesCursorId = ""
            notebooksCursorAt = ""
            notebooksCursorId = ""
            deletedNotebooksCursorAt = ""
            deletedNotebooksCursorId = ""
            attachmentsCursorAt = ""
            attachmentsCursorId = ""
            root.sendManifest()
        }

        function onPeerManifestReceived(manifest) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            root.sendLocalSnapshotFiltered(
                manifest.pageManifest || [],
                manifest.attachmentManifest || []
            )
        }

        function onAttachmentSnapshotReceivedAttachments(attachments) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            if (!DataStore || !attachments) return
            console.log("SYNC: received attachments", attachments.length)
            root._pendingIncomingAttachments.push(attachments)
            incomingSnapshotCoalesceTimer.start()
        }

        function onPageSnapshotReceivedPages(pages) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            if (!DataStore || !pages) return
            if (root.debugSyncUi) {
                var contentBytes = (pages || []).map(function(p) {
                    var md = (p && p.contentMarkdown) ? String(p.contentMarkdown) : ""
                    return md.length
                })
                console.log("SYNC_PROFILE: onPageSnapshotReceivedPages qml_receive contentBytes=", JSON.stringify(contentBytes))
            }
            console.log("SYNC: received pages", pages.length)
            root._pendingIncomingPages.push(pages)
            incomingSnapshotCoalesceTimer.start()
        }

        function onDeletedPageSnapshotReceivedPages(deletedPages) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            if (!DataStore || !deletedPages) return
            console.log("SYNC: received deleted pages", deletedPages.length)
            root._pendingIncomingDeletedPages.push(deletedPages)
            incomingSnapshotCoalesceTimer.start()
        }

        function onNotebookSnapshotReceivedNotebooks(notebooks) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            if (!DataStore || !notebooks) return
            console.log("SYNC: received notebooks", notebooks.length)
            root._pendingIncomingNotebooks.push(notebooks)
            incomingSnapshotCoalesceTimer.start()
        }

        function onDeletedNotebookSnapshotReceivedNotebooks(deletedNotebooks) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            if (!DataStore || !deletedNotebooks) return
            console.log("SYNC: received deleted notebooks", deletedNotebooks.length)
            root._pendingIncomingDeletedNotebooks.push(deletedNotebooks)
            incomingSnapshotCoalesceTimer.start()
        }

        function onBlockSnapshotReceivedBlocks(blocks) {
            if (pairingDialog && pairingDialog.visible) {
                return
            }
            if (!DataStore || !blocks) return
            console.log("SYNC: received blocks", blocks.length)
            root._pendingIncomingBlocks.push(blocks)
            incomingSnapshotCoalesceTimer.start()
        }
    }

    Timer {
        id: incomingSnapshotCoalesceTimer
        interval: 0
        repeat: false
        onTriggered: root.flushPendingIncomingSnapshots()
    }

    function flushPendingIncomingSnapshots() {
        const t0 = root.debugSyncUi ? Date.now() : 0
        const pendingPages = root._pendingIncomingPages
        const pendingDeletedPages = root._pendingIncomingDeletedPages
        const pendingNotebooks = root._pendingIncomingNotebooks
        const pendingDeletedNotebooks = root._pendingIncomingDeletedNotebooks
        const pendingAttachments = root._pendingIncomingAttachments
        const pendingBlocks = root._pendingIncomingBlocks
        root._pendingIncomingPages = []
        root._pendingIncomingDeletedPages = []
        root._pendingIncomingNotebooks = []
        root._pendingIncomingDeletedNotebooks = []
        root._pendingIncomingAttachments = []
        root._pendingIncomingBlocks = []

        const totalBatches = pendingPages.length + pendingDeletedPages.length +
            pendingNotebooks.length + pendingDeletedNotebooks.length +
            pendingAttachments.length + pendingBlocks.length
        if (totalBatches === 0) return

        if (root.debugSyncUi) {
            console.log("SYNCUI: flushPendingIncomingSnapshots",
                        "pages=", pendingPages.length,
                        "deletedPages=", pendingDeletedPages.length,
                        "notebooks=", pendingNotebooks.length,
                        "deletedNotebooks=", pendingDeletedNotebooks.length,
                        "attachments=", pendingAttachments.length,
                        "blocks=", pendingBlocks.length)
        }

        root.suppressOutgoingSnapshots++

        for (var i = 0; i < pendingAttachments.length; i++)
            DataStore.applyAttachmentUpdates(pendingAttachments[i])

        for (var p = 0; p < pendingPages.length; p++)
            DataStore.applyPageUpdates(pendingPages[p])

        for (var d = 0; d < pendingDeletedPages.length; d++)
            DataStore.applyDeletedPageUpdates(pendingDeletedPages[d])

        for (var n = 0; n < pendingNotebooks.length; n++) {
            if (DataStore.applyNotebookUpdates)
                DataStore.applyNotebookUpdates(pendingNotebooks[n])
        }

        for (var dn = 0; dn < pendingDeletedNotebooks.length; dn++) {
            if (DataStore.applyDeletedNotebookUpdates)
                DataStore.applyDeletedNotebookUpdates(pendingDeletedNotebooks[dn])
        }

        for (var b = 0; b < pendingBlocks.length; b++)
            DataStore.applyBlockUpdates(pendingBlocks[b])

        root.suppressOutgoingSnapshots--
        root.suppressOutgoingAfterRemoteApply("incoming-batch")
        root.scheduleOutgoingSnapshot()

        if (root.debugSyncUi && t0 > 0) {
            console.log("SYNC_PROFILE: flushPendingIncomingSnapshots elapsed_ms=", Date.now() - t0,
                        "batches=", totalBatches)
        }
    }

    Timer {
        id: outgoingSnapshotTimer
        // Avoid 0ms flood under active typing: tiny debounce improves end-to-end latency by
        // reducing snapshot queue buildup on sender and receiver.
        interval: root.bothAutoSyncEnabled ? root.realtimeSnapshotDebounceMs : root.fallbackSnapshotDebounceMs
        repeat: false
        onTriggered: {
            if (root.debugSyncUi) {
                console.log("SYNCUI: outgoingSnapshotTimer fired bothAuto=", root.bothAutoSyncEnabled,
                            "syncing=", appSyncController ? appSyncController.syncing : null,
                            "peerCount=", appSyncController ? appSyncController.peerCount : null)
            }
            root.sendLocalSnapshotCoalesced(false, "timer")
        }
    }

    Timer {
        id: outgoingSnapshotRateLimitTimer
        interval: 1
        repeat: false
        onTriggered: {
            if (!root.outgoingSnapshotPending) return
            const nextFull = root.outgoingSnapshotPendingFull
            const nextReason = root.outgoingSnapshotPendingReason
            root.outgoingSnapshotPending = false
            root.outgoingSnapshotPendingFull = false
            root.outgoingSnapshotPendingReason = ""
            root.sendLocalSnapshotCoalesced(nextFull, "rate-limit:" + nextReason)
        }
    }

    property string localCursorPageId: ""
    property int localCursorBlockIndex: -1
    property int localCursorPos: -1
    property string localTitlePreviewPageId: ""
    property string localTitlePreviewValue: ""

    function presenceTitlePreviewForPage(pageId) {
        if (!pageId || pageId === "") return ""
        if (localTitlePreviewPageId === pageId) {
            return localTitlePreviewValue || ""
        }
        if (currentPage && currentPage.id === pageId) {
            return currentPage.title || ""
        }
        return ""
    }

    Timer {
        id: presenceTimer
        interval: 50
        repeat: false
        onTriggered: {
            if (!appSyncController) return
            if (!SyncPreferences.autoSyncEnabled) return
            if (!appSyncController.syncing) {
                if (root.debugSyncUi) console.log("SYNCUI: sendPresence skip syncing=false")
                return
            }
            if (appSyncController.peerCount <= 0) {
                if (root.debugSyncUi) console.log("SYNCUI: sendPresence skip peerCount=0")
                return
            }
            if (root.debugSyncUi) {
                console.log("SYNCUI: sendPresence pageId=", localCursorPageId,
                            "block=", localCursorBlockIndex, "pos=", localCursorPos,
                            "titlePreviewPage=", localTitlePreviewPageId,
                            "titlePreviewValue=", localTitlePreviewValue,
                            "bothAuto=", root.bothAutoSyncEnabled)
            }
            const presencePageId = (localTitlePreviewPageId && localTitlePreviewPageId !== "")
                ? localTitlePreviewPageId
                : localCursorPageId
            const titlePreview = root.presenceTitlePreviewForPage(presencePageId)
            appSyncController.sendPresence(presencePageId,
                                           localCursorBlockIndex,
                                           localCursorPos,
                                           SyncPreferences.autoSyncEnabled,
                                           titlePreview)
        }
    }

    function shouldScheduleLiveSnapshot() {
        const nowMs = Date.now()
        return !root.pairingFlowActive &&
                root.suppressOutgoingSnapshots <= 0 &&
                nowMs >= root.remoteEchoSuppressUntilMs
    }

    function suppressOutgoingAfterRemoteApply(reason) {
        const why = reason ? String(reason) : "remote-apply"
        const nowMs = Date.now()
        const untilMs = nowMs + root.remoteEchoSuppressMs
        if (untilMs > root.remoteEchoSuppressUntilMs) {
            root.remoteEchoSuppressUntilMs = untilMs
        }
        if (root.debugSyncUi) {
            console.log("SYNCUI: suppress outgoing after remote apply reason=", why,
                        "untilMs=", root.remoteEchoSuppressUntilMs, "nowMs=", nowMs)
        }
    }

    function scheduleOutgoingSnapshot() {
        if (!SyncPreferences.autoSyncEnabled) return
        if (!shouldScheduleLiveSnapshot()) {
            if (root.debugSyncUi) {
                const remainMs = Math.max(0, root.remoteEchoSuppressUntilMs - Date.now())
                console.log("SYNCUI: scheduleOutgoingSnapshot suppressed",
                            "pairingFlowActive=", root.pairingFlowActive,
                            "suppressDepth=", root.suppressOutgoingSnapshots,
                            "remoteEchoRemainMs=", remainMs)
            }
            return
        }
        if (root.debugSyncUi) console.log("SYNCUI: scheduleOutgoingSnapshot()")
        if (root.outgoingSnapshotInFlight) {
            root.outgoingSnapshotPending = true
            root.outgoingSnapshotPendingFull = root.outgoingSnapshotPendingFull || false
            root.outgoingSnapshotPendingReason = "schedule"
            if (root.debugSyncUi) {
                console.log("SYNCUI: scheduleOutgoingSnapshot coalesced in-flight")
            }
            return
        }
        outgoingSnapshotTimer.restart()
    }

    function sendLocalSnapshotCoalesced(full, reason) {
        const wantFull = !!full
        const why = reason ? String(reason) : "unknown"
        if (root.outgoingSnapshotInFlight) {
            root.outgoingSnapshotPending = true
            root.outgoingSnapshotPendingFull = root.outgoingSnapshotPendingFull || wantFull
            root.outgoingSnapshotPendingReason = why
            if (root.debugSyncUi) {
                console.log("SYNCUI: coalesce outgoing snapshot queued full=", wantFull, "reason=", why)
            }
            return
        }

        const nowMs = Date.now()
        const minIntervalMs = root.bothAutoSyncEnabled
            ? root.realtimeSnapshotMinIntervalMs
            : root.fallbackSnapshotMinIntervalMs
        const elapsedMs = root.lastOutgoingSnapshotSentAtMs > 0
            ? (nowMs - root.lastOutgoingSnapshotSentAtMs)
            : minIntervalMs
        if (elapsedMs < minIntervalMs) {
            root.outgoingSnapshotPending = true
            root.outgoingSnapshotPendingFull = root.outgoingSnapshotPendingFull || wantFull
            root.outgoingSnapshotPendingReason = why
            const waitMs = Math.max(1, minIntervalMs - elapsedMs)
            outgoingSnapshotRateLimitTimer.interval = waitMs
            if (!outgoingSnapshotRateLimitTimer.running) {
                outgoingSnapshotRateLimitTimer.start()
            }
            if (root.debugSyncUi) {
                console.log("SYNCUI: coalesce outgoing snapshot rate-limited",
                            "waitMs=", waitMs, "full=", wantFull, "reason=", why)
            }
            return
        }

        root.outgoingSnapshotInFlight = true
        root.lastOutgoingSnapshotSentAtMs = nowMs
        if (root.debugSyncUi) {
            console.log("SYNCUI: coalesce outgoing snapshot start full=", wantFull, "reason=", why)
        }
        try {
            root.sendLocalSnapshot(wantFull)
        } finally {
            root.outgoingSnapshotInFlight = false
            if (root.outgoingSnapshotPending) {
                const nextFull = root.outgoingSnapshotPendingFull
                const nextReason = root.outgoingSnapshotPendingReason
                root.outgoingSnapshotPending = false
                root.outgoingSnapshotPendingFull = false
                root.outgoingSnapshotPendingReason = ""
                if (root.debugSyncUi) {
                    console.log("SYNCUI: coalesce outgoing snapshot drain full=", nextFull, "reason=", nextReason)
                }
                scheduleLater(function() {
                    root.sendLocalSnapshotCoalesced(nextFull, "drain:" + nextReason)
                })
            }
        }
    }

    function requestManualSync() {
        tryStartSync()
        if (root.debugSyncUi) console.log("SYNCUI: requestManualSync()")
        outgoingSnapshotTimer.restart()
    }

    Connections {
        target: SyncPreferences

        function onAutoSyncEnabledChanged() {
            if (!SyncPreferences.autoSyncEnabled) {
                outgoingSnapshotTimer.stop()
                presenceTimer.stop()
                return
            }
            scheduleOutgoingSnapshot()
            presenceTimer.restart()
        }
    }

    Connections {
        target: appSyncController
        enabled: appSyncController !== null

        function onSyncingChanged() {
            if (root.debugSyncUi) console.log("SYNCUI: syncingChanged syncing=", appSyncController.syncing)
            if (appSyncController.syncing) presenceTimer.restart()
        }

        function onPeerCountChanged() {
            if (root.debugSyncUi) console.log("SYNCUI: peerCountChanged peerCount=", appSyncController.peerCount)
            if (appSyncController.peerCount > 0) presenceTimer.restart()
        }
    }

    Connections {
        target: appSyncController

        function onRemotePresenceChanged() {
            if (root.debugSyncUi && appSyncController) {
                console.log("SYNCUI: remotePresenceChanged remoteAuto=", appSyncController.remoteAutoSyncEnabled,
                            "pageId=", appSyncController.remoteCursorPageId,
                            "block=", appSyncController.remoteCursorBlockIndex,
                            "pos=", appSyncController.remoteCursorPos,
                            "remoteCursors=", JSON.stringify(appSyncController.remoteCursors))
            }
        }
    }

    function advanceCursorFrom(items, cursorAtKey, cursorIdKey, cursorAtField, idField) {
        var r = SyncSnapshotBuilder.advanceCursorFrom(items, root[cursorAtKey], root[cursorIdKey], cursorAtField, idField)
        root[cursorAtKey] = r.cursorAt
        root[cursorIdKey] = r.cursorId
    }

    function sendManifest() {
        if (!DataStore || !appSyncController) return
        if (!appSyncController.syncing || appSyncController.peerCount <= 0) return
        const t0 = root.debugSyncUi ? Date.now() : 0
        const pageManifest = DataStore.getPageManifest()
        const attachmentManifest = DataStore.getAttachmentManifest()
        root._lastLocalManifest = pageManifest
        root._lastLocalAttachmentManifest = attachmentManifest
        const payload = {
            v: 3,
            workspaceId: appSyncController.workspaceId,
            manifestOnly: true,
            pageManifest: pageManifest,
            attachmentManifest: attachmentManifest,
            pages: []
        }
        const json = JSON.stringify(payload)
        if (root.debugSyncUi) {
            console.log("SYNCUI: sendManifest pages=" + pageManifest.length
                        + " attachments=" + attachmentManifest.length
                        + " bytes=" + json.length
                        + " build_ms=" + (Date.now() - t0))
        }
        appSyncController.sendPageSnapshot(json)
    }

    function sendLocalSnapshotFiltered(peerPageManifest, peerAttachmentManifest) {
        if (!DataStore || !appSyncController) return
        if (!appSyncController.syncing || appSyncController.peerCount <= 0) return
        if (root.suppressOutgoingSnapshots > 0) return

        const t0 = root.debugSyncUi ? Date.now() : 0

        const pages = DataStore.getPagesForSyncFiltered(peerPageManifest || [])
        const deletedPages = DataStore.getDeletedPagesForSync()
        const notebooks = DataStore.getNotebooksForSync ? DataStore.getNotebooksForSync() : []
        const deletedNotebooks = DataStore.getDeletedNotebooksForSync ? DataStore.getDeletedNotebooksForSync() : []
        // Only send attachments the peer doesn't already have.
        const attachments = DataStore.getAttachmentsForSyncFiltered(peerAttachmentManifest || [])

        if (root.debugSyncUi) {
            console.log("SYNCUI: sendLocalSnapshotFiltered"
                        + " peer_pages=" + (peerPageManifest ? peerPageManifest.length : 0)
                        + " peer_attachments=" + (peerAttachmentManifest ? peerAttachmentManifest.length : 0)
                        + " pages_to_send=" + pages.length
                        + " attachments_to_send=" + attachments.length
                        + " query_ms=" + (Date.now() - t0))
        }

        const basePayload = SyncSnapshotBuilder.buildPayloadBase(appSyncController.workspaceId, { full: true })
        const itemsByCategory = {
            pages: pages,
            deletedPages: deletedPages,
            notebooks: notebooks,
            deletedNotebooks: deletedNotebooks,
            attachments: attachments
        }

        root._lastSentByPageId = ({})
        const contentByPageId = {}
        for (let i = 0; i < pages.length; i++) {
            const p = pages[i] || {}
            const pid = p.pageId || ""
            if (pid) contentByPageId[pid] = { content: String(p.contentMarkdown || ""), updatedAt: p.updatedAt || "" }
        }

        const payloads = SyncSnapshotBuilder.buildChunkedPayloads(basePayload, itemsByCategory, true, root.maxSnapshotPayloadBytes)
        for (let payloadIndex = 0; payloadIndex < payloads.length; payloadIndex++) {
            const payload = payloads[payloadIndex] || {}
            // Batch all _lastSentByPageId updates for this chunk in a single object copy.
            const chunkPages = payload.pages || []
            if (chunkPages.length > 0) {
                const next = Object.assign({}, root._lastSentByPageId)
                for (let i = 0; i < chunkPages.length; i++) {
                    const p = chunkPages[i] || {}
                    const pid = p.pageId || ""
                    if (!pid) continue
                    const info = contentByPageId[pid]
                    if (info) next[pid] = { content: info.content, updatedAt: info.updatedAt }
                }
                root._lastSentByPageId = next
            }
            appSyncController.sendPageSnapshot(JSON.stringify(payload))
        }

        // Advance cursors to cover ALL local items (not just filtered ones), so the next
        // delta sync only picks up changes made after this manifest exchange.
        const fullPageManifest = root._lastLocalManifest
        if (fullPageManifest && fullPageManifest.length > 0) {
            advanceCursorFrom(fullPageManifest, "pagesCursorAt", "pagesCursorId", "updatedAt", "pageId")
        }
        advanceCursorFrom(deletedPages, "deletedPagesCursorAt", "deletedPagesCursorId", "deletedAt", "pageId")
        advanceCursorFrom(notebooks, "notebooksCursorAt", "notebooksCursorId", "updatedAt", "notebookId")
        advanceCursorFrom(deletedNotebooks, "deletedNotebooksCursorAt", "deletedNotebooksCursorId", "deletedAt", "notebookId")
        const fullAttachmentManifest = root._lastLocalAttachmentManifest
        if (fullAttachmentManifest && fullAttachmentManifest.length > 0) {
            advanceCursorFrom(fullAttachmentManifest, "attachmentsCursorAt", "attachmentsCursorId", "updatedAt", "attachmentId")
        } else {
            advanceCursorFrom(attachments, "attachmentsCursorAt", "attachmentsCursorId", "updatedAt", "attachmentId")
        }

        if (root.debugSyncUi) {
            console.log("SYNCUI: sendLocalSnapshotFiltered done total_ms=" + (Date.now() - t0))
        }
    }

    function sendLocalSnapshot(full) {
        if (!DataStore || !appSyncController) {
            if (root.debugSyncUi) console.log("SYNCUI: sendLocalSnapshot skip missing DataStore/appSyncController")
            return
        }
        if (!appSyncController.syncing) {
            if (root.debugSyncUi) console.log("SYNCUI: sendLocalSnapshot skip syncing=false")
            return
        }
        if (appSyncController.peerCount <= 0) {
            if (root.debugSyncUi) console.log("SYNCUI: sendLocalSnapshot skip peerCount=0")
            return
        }

        const _t0 = root.debugSyncUi ? Date.now() : 0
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
            var neededIds = SyncSnapshotBuilder.collectAttachmentIdsFromPages(pages)
            if (neededIds.length > 0) {
                var byIds = DataStore.getAttachmentsByIds(neededIds)
                var notYetSent = SyncSnapshotBuilder.filterAttachmentsNotYetSent(
                    byIds, attachmentsCursorAt, attachmentsCursorId, "updatedAt", "attachmentId")
                attachments = SyncSnapshotBuilder.mergeAttachments(attachments, notYetSent)
            }
        }
        if (root.debugSyncUi) {
            console.log("SYNCUI: sendLocalSnapshot fetch_ms=" + (Date.now() - _t0)
                        + " full=" + full
                        + " pages=" + (pages ? pages.length : 0)
                        + " deletedPages=" + (deletedPages ? deletedPages.length : 0)
                        + " notebooks=" + (notebooks ? notebooks.length : 0)
                        + " attachments=" + (attachments ? attachments.length : 0))
        }

        if (!full && (!pages || pages.length === 0) &&
            (!deletedPages || deletedPages.length === 0) &&
            (!notebooks || notebooks.length === 0) &&
            (!deletedNotebooks || deletedNotebooks.length === 0) &&
            (!attachments || attachments.length === 0)) {
            if (root.debugSyncUi) console.log("SYNCUI: sendLocalSnapshot noop (no deltas)")
            return
        }

        function maybePatchPages(pageList) {
            if (!pageList || pageList.length === 0) return pageList
            if (!TextDiff) return pageList
            var out = []
            for (var i = 0; i < pageList.length; i++) {
                var p = pageList[i] || {}
                var pageId = p.pageId || ""
                var content = (p.contentMarkdown !== undefined) ? String(p.contentMarkdown) : ""
                var updatedAt = p.updatedAt || ""
                var lastSent = root._lastSentByPageId[pageId]
                var usePatch = !full && lastSent && lastSent.content !== undefined && TextDiff.computeContentPatch
                if (usePatch) {
                    var patch = TextDiff.computeContentPatch(lastSent.content, content)
                    if (patch && patch.length > 0 && patch.length < content.length) {
                        var patched = {}
                        for (var k in p) patched[k] = p[k]
                        delete patched.contentMarkdown
                        patched.contentPatch = patch
                        patched.baseUpdatedAt = lastSent.updatedAt || ""
                        out.push(patched)
                        continue
                    }
                }
                out.push(p)
            }
            return out
        }

        if (full) root._lastSentByPageId = ({})
        var pagesToSend = full ? pages : maybePatchPages(pages)

        var basePayload = SyncSnapshotBuilder.buildPayloadBase(appSyncController.workspaceId, { full: full })
        var itemsByCategory = {
            pages: pagesToSend,
            deletedPages: deletedPages,
            notebooks: notebooks,
            deletedNotebooks: deletedNotebooks,
            attachments: attachments
        }
        var contentByPageId = {}
        for (var i = 0; i < pages.length; i++) {
            var p = pages[i] || {}
            var id = p.pageId || ""
            if (id) contentByPageId[id] = { content: String(p.contentMarkdown || ""), updatedAt: p.updatedAt || "" }
        }
        const payloads = SyncSnapshotBuilder.buildChunkedPayloads(basePayload, itemsByCategory, full, root.maxSnapshotPayloadBytes)
        for (let payloadIndex = 0; payloadIndex < payloads.length; payloadIndex++) {
            const payload = payloads[payloadIndex] || {}
            // Batch all _lastSentByPageId updates for this chunk in a single object copy
            // to avoid the O(P²) per-page copy that was here before.
            var chunkPages = payload.pages || []
            if (chunkPages.length > 0) {
                var next = Object.assign({}, root._lastSentByPageId)
                for (var i = 0; i < chunkPages.length; i++) {
                    var p = chunkPages[i] || {}
                    var pageId = p.pageId || ""
                    if (!pageId) continue
                    var info = contentByPageId[pageId]
                    if (info) next[pageId] = { content: info.content, updatedAt: info.updatedAt }
                }
                root._lastSentByPageId = next
            }
            const _tStr = root.debugSyncUi ? Date.now() : 0
            var json = JSON.stringify(payload)
            if (root.debugSyncUi) {
                const _strMs = Date.now() - _tStr
                var contentBytes = (payload.pages || []).map(function(p) {
                    var md = (p && p.contentMarkdown) ? String(p.contentMarkdown) : ""
                    var patch = (p && p.contentPatch) ? String(p.contentPatch) : ""
                    return md ? md.length : (patch ? "patch:" + patch.length : 0)
                })
                console.log("SYNCUI: sendLocalSnapshot chunk full=", payload.full,
                            "bytes=", json.length,
                            "pages=", payload.pages.length,
                            "contentBytes=", JSON.stringify(contentBytes),
                            "deleted=", payload.deletedPages.length,
                            "notebooks=", payload.notebooks.length,
                            "attachments=", payload.attachments.length,
                            "stringify_ms=", _strMs)
            }
            appSyncController.sendPageSnapshot(json)
        }

        advanceCursorFrom(pagesToSend, "pagesCursorAt", "pagesCursorId", "updatedAt", "pageId")
        advanceCursorFrom(deletedPages, "deletedPagesCursorAt", "deletedPagesCursorId", "deletedAt", "pageId")
        advanceCursorFrom(notebooks, "notebooksCursorAt", "notebooksCursorId", "updatedAt", "notebookId")
        advanceCursorFrom(deletedNotebooks, "deletedNotebooksCursorAt", "deletedNotebooksCursorId", "deletedAt", "notebookId")
        advanceCursorFrom(attachments, "attachmentsCursorAt", "attachmentsCursorId", "updatedAt", "attachmentId")

        if (root.debugSyncUi) {
            console.log("SYNCUI: sendLocalSnapshot done total_ms=" + (Date.now() - _t0))
        }
    }

    function tryStartSync() {
        if (root.syncDisabled) return
        if (!appSyncController) return
        if (appSyncController.syncing) return
        if (root.pairingFlowActive) {
            if (root.debugSyncUi) {
                console.log("SYNCUI: tryStartSync suppressed pairingFlowActive=true mode=",
                            pairingDialog ? pairingDialog.mode : "",
                            "previousSyncingState=", pairingDialog ? pairingDialog.previousSyncingState : null)
            }
            return
        }

        // Prefer persisted workspace name.
        if (appSyncController.tryAutoStart("Zinc Device")) {
            console.log("SYNC: auto-started from settings")
            return
        }

        // Fallback: recover from previously paired devices only when they all agree on one workspace.
        if (DataStore) {
            var devices = DataStore.getPairedDevices()
            if (devices && devices.length > 0) {
                var uniqueWorkspaceNames = []
                for (var i = 0; i < devices.length; i++) {
                    var candidate = devices[i] && devices[i].workspaceName ? devices[i].workspaceName : ""
                    if (candidate === "") continue
                    if (uniqueWorkspaceNames.indexOf(candidate) >= 0) continue
                    uniqueWorkspaceNames.push(candidate)
                }
                if (uniqueWorkspaceNames.length === 1) {
                    var wsName = uniqueWorkspaceNames[0]
                    if (appSyncController.configure(wsName, "Zinc Device")) {
                        appSyncController.startSync()
                        console.log("SYNC: started from paired devices workspaceName", wsName)
                    }
                }
            }
        }

        // Not configured yet: start a passive listener so other devices can pair via hostname.
        if (appSyncController.startPairingListener) {
            if (appSyncController.startPairingListener("Zinc Device")) {
                console.log("SYNC: started pairing listener")
            }
        }
    }

    // Opportunistic direct reconnect to paired endpoints (useful when discovery is slow/unavailable).
    Timer {
        id: syncReconnectTimer
        interval: 5000
        repeat: true
        running: !root.syncDisabled
        onTriggered: {
            if (root.pairingFlowActive) {
                if (root.debugSyncUi) {
                    console.log("SYNCUI: syncReconnectTimer suppressed pairingFlowActive=true")
                }
                return
            }
            tryStartSync()
            if (!DataStore || !appSyncController) return
            if (!appSyncController.syncing) return

            var devices = DataStore.getPairedDevices()
            for (var i = 0; i < devices.length; i++) {
                var d = devices[i]
                if (!d) continue
                if (!d.deviceId || !d.host || !d.port) continue
                if (d.port <= 0) continue
                if (d.workspaceName && d.workspaceName !== "" && d.workspaceName !== appSyncController.workspaceId) continue
                if (appSyncController.isPeerConnected && appSyncController.isPeerConnected(d.deviceId)) continue
                var blockedUntil = blockedReconnectUntilByDeviceId[d.deviceId]
                if (blockedUntil && Date.now() < blockedUntil) continue
                if (blockedUntil && Date.now() >= blockedUntil) delete blockedReconnectUntilByDeviceId[d.deviceId]
                appSyncController.connectToPeer(d.deviceId, d.host, d.port)
            }
        }
    }
    
    // Handle Android back button
    onClosing: function(close) {
        if (isMobile && mobileStack.depth > 1) {
            close.accepted = false
            mobileStack.pop()
            return
        }
        if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: closing -> flush settings")
        root.persistWindowGeometry()
        windowPositionSettings.sync()
    }
}
