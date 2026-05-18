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
    property bool mobilePagesListRefreshDeferred: false
    property bool startupPageAppliedDesktop: false
    property bool startupPageAppliedMobile: false
    property var pendingStartupCursorHint: null
    property int pendingSearchBlockIndex: -1
    property string pendingSearchBlockId: ""
    readonly property bool debugSearchUi: developerConsoleController.debugSearchUi
    readonly property bool debugUi: developerConsoleController.debugUi
    readonly property bool debugSyncUi: developerConsoleController.debugSyncUi
    property var pendingCursorPersist: null
    property int editorMode: 0 // 0=hybrid, 1=plaintext markdown
    property bool editorFullWidth: false
    property bool developerConsoleVisible: false
    property bool developerConsolePoppedOut: false
    property var viewBackHistory: []
    property var viewForwardHistory: []
    readonly property bool pairingFlowActive: pairingDialog && pairingDialog.visible
    readonly property bool mobileEditorIsOpen: isMobile && mobileStack && mobileStack.depth > 1

    function refreshMobilePagesListNow() {
        if (!DataStore) return
        const t1 = root.debugSyncUi ? Date.now() : 0
        root.mobilePagesList = DataStore.getAllPages()
        root.mobilePagesListRefreshDeferred = false
        if (root.debugSyncUi && t1 > 0) {
            console.log("SYNC_PROFILE: onPagesChanged getAllPages_ms=", Date.now() - t1)
        }
    }

    function currentPageIcon() {
        return root.currentPage && root.currentPage.icon ? root.currentPage.icon : "📄"
    }

    function currentPageFromPage(page, fallbackId) {
        if (!page) return null
        const id = page.pageId || page.id || fallbackId || ""
        if (id === "") return null
        return {
            id: id,
            title: page.title || "Untitled",
            icon: page.icon || "📄",
            createdAt: page.createdAt || "",
            updatedAt: page.updatedAt || ""
        }
    }

    function setCurrentPageIcon(pageId, icon) {
        if (!pageId || pageId === "") return
        const nextIcon = icon && icon !== "" ? icon : "📄"
        if (DataStore && DataStore.setPageIcon) {
            DataStore.setPageIcon(pageId, nextIcon)
        }
        if (root.currentPage && root.currentPage.id === pageId) {
            root.currentPage = {
                id: root.currentPage.id,
                title: root.currentPage.title || "Untitled",
                icon: nextIcon,
                createdAt: root.currentPage.createdAt || "",
                updatedAt: root.currentPage.updatedAt || ""
            }
        }
        if (pageTree && pageTree.updatePageIconPreview) {
            pageTree.updatePageIconPreview(pageId, nextIcon)
        }
        if (typeof mobilePageTree !== "undefined" && mobilePageTree && mobilePageTree.updatePageIconPreview) {
            mobilePageTree.updatePageIconPreview(pageId, nextIcon)
        }
        root.scheduleOutgoingSnapshot()
    }

    function requestMobilePagesListRefresh() {
        if (!isMobile) return
        if (root.mobileEditorIsOpen) {
            root.mobilePagesListRefreshDeferred = true
            if (root.debugSyncUi) {
                console.log("SYNCUI: mobilePagesList refresh deferred editorOpen=", root.mobileEditorIsOpen)
            }
            return
        }
        scheduleLater(root.refreshMobilePagesListNow)
    }

    function flushDeferredMobilePagesListRefreshIfPossible() {
        if (!root.mobilePagesListRefreshDeferred || root.mobileEditorIsOpen) return
        scheduleLater(root.refreshMobilePagesListNow)
    }

    function resetSyncSessionState() {
        blockedReconnectUntilByDeviceId = ({})
        repairPromptedUntilByDeviceId = ({})
        repairRejectedByDeviceId = ({})
        if (appSyncController && appSyncController.resetSyncSessionState) {
            appSyncController.resetSyncSessionState()
        }
    }

    SyncController {
        id: appSyncController
        dataStore: DataStore
        applyIncomingEnabled: !(pairingDialog && pairingDialog.visible)
        localAutoSyncEnabled: SyncPreferences.autoSyncEnabled
        pairingFlowActive: root.pairingFlowActive

        onError: function(message) {
            console.log("SYNC: error", message)
        }

        onSyncingChanged: console.log("SYNC: syncing=", appSyncController.syncing, "peerCount=", appSyncController.peerCount)
    }

    DeveloperConsoleController {
        id: developerConsoleController
        dataStore: DataStore
        readWholeLogFile: GeneralPreferences.developerConsoleReadWholeLogFile
        logTailLineCount: GeneralPreferences.developerConsoleLogTailLineCount
    }
    
    // Detect mobile (Android) vs desktop
    readonly property bool isMobile: Qt.platform.os === "android" || Qt.platform.os === "ios" || width < 600
    readonly property bool isMobilePlatform: Qt.platform.os === "android" || Qt.platform.os === "ios"
    readonly property bool gammaRaySafeModeEnabled: (typeof gammaRaySafeMode !== "undefined") && !!gammaRaySafeMode
    readonly property bool syncDisabled: Qt.application.arguments.indexOf("--no-sync") !== -1 || gammaRaySafeModeEnabled
    readonly property bool databaseActive: DataStore && DataStore.schemaVersion >= 0
    readonly property bool windowPositionPersistenceEnabled: Qt.application.name !== "zinc_qml_tests"
    readonly property bool debugWindowGeometry: developerConsoleController.debugWindowGeometry
    readonly property string windowPlatformPlugin: (Qt.platform && Qt.platform.pluginName) ? Qt.platform.pluginName : ""
    property bool windowGeometryPersistenceStarted: false
    property bool windowGeometryRestoreInProgress: false
    readonly property int windowGeometryPersistDebounceMs: 120
    readonly property bool uiLayoutPersistenceEnabled: Qt.application.name !== "zinc_qml_tests"
    property int pageTreeSidebarWidth: ThemeManager.sidebarWidth

    Settings {
        id: windowPositionSettings
        category: "WindowGeometry"
    }

    Settings {
        id: uiLayoutSettings
        category: "UILayout"
    }

    function normalizedPageTreeSidebarWidth(value) {
        const numeric = Number(value)
        if (!isFinite(numeric)) return ThemeManager.sidebarWidth
        return Math.max(ThemeManager.sidebarCollapsedWidth, Math.min(400, Math.round(numeric)))
    }

    function restorePageTreeSidebarWidth() {
        if (!root.uiLayoutPersistenceEnabled) return
        if (root.isMobilePlatform) return
        root.pageTreeSidebarWidth = root.normalizedPageTreeSidebarWidth(
                    uiLayoutSettings.value("pageTreeWidth", ThemeManager.sidebarWidth))
    }

    function capturePageTreeSidebarWidth() {
        if (root.isMobile || root.sidebarCollapsed || !sidebar) return
        root.pageTreeSidebarWidth = root.normalizedPageTreeSidebarWidth(sidebar.width)
    }

    function persistPageTreeSidebarWidth() {
        if (!root.uiLayoutPersistenceEnabled) return
        if (root.isMobilePlatform) return
        root.capturePageTreeSidebarWidth()
        uiLayoutSettings.setValue("pageTreeWidth", root.pageTreeSidebarWidth)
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
        sequences: [ShortcutPreferences.focusPageTreeShortcut, "Meta+E"]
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
        enabled: !isMobile && root.canNavigateBackInHistory()
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.navigateBackShortcut
        onActivated: root.navigateBackInHistory()
    }

    Shortcut {
        enabled: !isMobile && root.canNavigateForwardInHistory()
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.navigateForwardShortcut
        onActivated: root.navigateForwardInHistory()
    }

    Shortcut {
        enabled: !isMobile
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.openSettingsShortcut
        onActivated: settingsDialog.open()
    }

    Shortcut {
        enabled: root.databaseActive
        context: Qt.ApplicationShortcut
        sequence: "F12"
        onActivated: developerConsoleVisible = !developerConsoleVisible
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

        onDepthChanged: root.flushDeferredMobilePagesListRefreshIfPossible()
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
                    debugUi: root.debugUi
                    debugSyncUi: root.debugSyncUi
                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                    showNewPageButton: false
                    showNewNotebookButton: false
                    showSortButton: false
                    showExpandArrowsAlways: true
                    actionsAlwaysVisible: true
                    actionButtonSize: 44
                    activateOnSingleTap: false
                    deferStorageReloads: root.isMobile && mobileStack.depth > 1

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
                        text: root.currentPage ? (root.currentPageIcon() + " " + root.displayPageTitle(root.currentPage.id, root.currentPage.title)) : "📄 Note"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeLarge
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                    
                    ToolButton {
                        id: mobileEditorMenuButton
                        objectName: "mobileEditorMenuButton"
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
                        onClicked: mobileEditorOptionsMenu.popup()

                        Menu {
                            id: mobileEditorOptionsMenu
                            objectName: "mobileEditorOptionsMenu"

                            MenuItem {
                                objectName: "mobileEditorFullWidthMenuItem"
                                text: "Full-width view"
                                checkable: true
                                checked: root.editorFullWidth
                                onTriggered: root.persistEditorFullWidth(!root.editorFullWidth)
                            }
                        }
                    }
                }
            }
            
            BlockEditor {
                id: mobileBlockEditor
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: mobileDeveloperConsole.visible ? mobileDeveloperConsole.top : parent.bottom
                enabled: root.databaseActive
                pageTitle: root.currentPage ? root.displayPageTitle(root.currentPage.id, root.currentPage.title) : ""
                pageIcon: root.currentPageIcon()
                pageCreatedAt: root.currentPage ? (root.currentPage.createdAt || "") : ""
                pageUpdatedAt: root.currentPage ? (root.currentPage.updatedAt || "") : ""
                availablePages: pageTree.getAllPages()
                realtimeSyncEnabled: root.bothAutoSyncEnabled
                debugSyncUi: root.debugSyncUi
                debugSearchUi: root.debugSearchUi
                debugUi: root.debugUi
                debugKanban: developerConsoleController.debugKanban
                showRemoteCursor: root.bothAutoSyncEnabled
                remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                fullWidth: root.editorFullWidth
                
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

                onPageIconSelected: function(pageId, icon) {
                    root.setCurrentPageIcon(pageId, icon)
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

            DeveloperConsolePane {
                id: mobileDeveloperConsole
                objectName: "mobileDeveloperConsole"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Math.min(parent.height * 0.45, 280)
                maximumPaneHeight: parent.height * 0.75
                controller: developerConsoleController
                visible: root.developerConsoleVisible && !root.developerConsolePoppedOut
                onPopOutRequested: function(popOut) { root.developerConsolePoppedOut = popOut }
                onCloseRequested: root.developerConsoleVisible = false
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
            
            SplitView.preferredWidth: sidebarCollapsed ? ThemeManager.sidebarCollapsedWidth : root.pageTreeSidebarWidth
            SplitView.minimumWidth: ThemeManager.sidebarCollapsedWidth
            SplitView.maximumWidth: 400
            
            color: ThemeManager.surface

            onWidthChanged: root.capturePageTreeSidebarWidth()
            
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
                    debugUi: root.debugUi
                    debugSyncUi: root.debugSyncUi
                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                    visible: !sidebarCollapsed
                    showNewPageButton: false
                    showNewNotebookButton: false
                    showSortButton: false
                    deferStorageReloads: root.isMobile

                    onNewNotebookRequested: mobilePageTree.beginNewNotebook()

                    onPageActivatedByKeyboard: function(pageId, title) {
                        scheduleLater(() => root.focusActiveEditor())
                    }

                    onEditorFocusRequested: {
                        scheduleLater(() => root.focusActiveEditor())
                    }
                    
                    onPageSelected: function(pageId, title) {
                        root.navigateToPage(pageId, {
                            recordHistory: true,
                            syncSelection: false,
                            openMobileEditor: true
                        })
                    }
                    
                    onPagesChanged: {
                        root.requestMobilePagesListRefresh()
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
                id: editorContent
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: desktopDeveloperConsole.visible ? desktopDeveloperConsole.top : parent.bottom

                readonly property int editorHeaderActionsFirstRowWidth: editorHeaderActions.implicitWidth
                    + ThemeManager.spacingSmall * 2
                    + ThemeManager.spacingMedium
                readonly property bool editorHeaderActionsUnderFormatBar: root.editorMode === 0
                    && editorHeaderActionsFirstRowWidth > 0
                    && width < editorHeaderActionsFirstRowWidth + 400 + ThemeManager.spacingMedium

                StackLayout {
                    id: editorStack
                    anchors.fill: parent
                    currentIndex: root.editorMode === 1 ? 1 : 0

                    BlockEditor {
                        id: blockEditor
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        topLeftReservedWidth: ThemeManager.spacingMedium
                        topRightReservedWidth: editorContent.editorHeaderActionsUnderFormatBar
                            ? ThemeManager.spacingMedium
                            : editorHeaderActions.width + ThemeManager.spacingSmall * 3
                        enabled: root.databaseActive
                        pageTitle: currentPage ? root.displayPageTitle(currentPage.id, currentPage.title) : ""
                        pageIcon: root.currentPageIcon()
                        pageCreatedAt: currentPage ? (currentPage.createdAt || "") : ""
                        pageUpdatedAt: currentPage ? (currentPage.updatedAt || "") : ""
                        availablePages: pageTree.getAllPages()
                        realtimeSyncEnabled: root.bothAutoSyncEnabled
                        debugSyncUi: root.debugSyncUi
                        debugSearchUi: root.debugSearchUi
                        debugUi: root.debugUi
                        debugKanban: developerConsoleController.debugKanban
                        showRemoteCursor: root.bothAutoSyncEnabled
                        remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                        remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                        remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                        remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                        fullWidth: root.editorFullWidth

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

                        onPageIconSelected: function(pageId, icon) {
                            root.setCurrentPageIcon(pageId, icon)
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
                        pageIcon: root.currentPageIcon()
                        pageCreatedAt: currentPage ? (currentPage.createdAt || "") : ""
                        pageUpdatedAt: currentPage ? (currentPage.updatedAt || "") : ""
                        availablePages: pageTree.getAllPages()
                        debugSearchUi: root.debugSearchUi
                        debugSyncUi: root.debugSyncUi
                        showRemoteCursor: root.bothAutoSyncEnabled
                        remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                        fullWidth: root.editorFullWidth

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

                        onPageIconSelected: function(pageId, icon) {
                            root.setCurrentPageIcon(pageId, icon)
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
                    anchors.topMargin: editorContent.editorHeaderActionsUnderFormatBar
                        ? Math.max(ThemeManager.spacingSmall, blockEditor.topOverlayReservedHeight)
                        : ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    ToolButton {
                        id: viewHistoryBackButton
                        text: "←"
                        enabled: root.databaseActive && root.currentPage !== null && root.canNavigateBackInHistory()
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive
                                   : parent.hovered ? ThemeManager.surfaceHover
                                                    : "transparent"
                        }
                        onClicked: root.navigateBackInHistory()
                        ToolTip.visible: hovered
                        ToolTip.text: "Back"
                    }

                    ToolButton {
                        id: viewHistoryForwardButton
                        text: "→"
                        enabled: root.databaseActive && root.currentPage !== null && root.canNavigateForwardInHistory()
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive
                                   : parent.hovered ? ThemeManager.surfaceHover
                                                    : "transparent"
                        }
                        onClicked: root.navigateForwardInHistory()
                        ToolTip.visible: hovered
                        ToolTip.text: "Forward"
                    }

                    ToolButton {
                        id: editorModeToggleButton
                        text: root.editorModeToggleLabel()
                        enabled: root.databaseActive && root.currentPage !== null
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive
                                   : parent.hovered ? ThemeManager.surfaceHover
                                                    : "transparent"
                        }
                        onClicked: root.switchEditorMode()
                    }

                    ToolButton {
                        id: desktopEditorMenuButton
                        objectName: "desktopEditorMenuButton"
                        text: "⋯"
                        enabled: root.databaseActive && root.currentPage !== null
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: 20
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive
                                   : parent.hovered ? ThemeManager.surfaceHover
                                                    : "transparent"
                        }
                        onClicked: desktopEditorOptionsMenu.popup()
                        ToolTip.visible: hovered
                        ToolTip.text: "Editor options"

                        Menu {
                            id: desktopEditorOptionsMenu
                            objectName: "desktopEditorOptionsMenu"

                            MenuItem {
                                objectName: "desktopEditorFullWidthMenuItem"
                                text: "Full-width view"
                                checkable: true
                                checked: root.editorFullWidth
                                onTriggered: root.persistEditorFullWidth(!root.editorFullWidth)
                            }
                        }
                    }
                }
            }

            DeveloperConsolePane {
                id: desktopDeveloperConsole
                objectName: "desktopDeveloperConsole"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Math.min(parent.height * 0.35, 280)
                maximumPaneHeight: parent.height * 0.75
                controller: developerConsoleController
                visible: root.developerConsoleVisible && !root.developerConsolePoppedOut
                onPopOutRequested: function(popOut) { root.developerConsolePoppedOut = popOut }
                onCloseRequested: root.developerConsoleVisible = false
            }
        }
    }

    Window {
        id: developerConsoleWindow
        title: "Zinc Developer Console"
        width: 900
        height: 520
        minimumWidth: 520
        minimumHeight: 260
        visible: root.developerConsoleVisible && root.developerConsolePoppedOut
        color: ThemeManager.background

        onClosing: function(close) {
            root.developerConsoleVisible = false
            root.developerConsolePoppedOut = false
        }

        DeveloperConsolePane {
            anchors.fill: parent
            controller: developerConsoleController
            resizable: false
            poppedOut: true
            onPopOutRequested: function(popOut) { root.developerConsolePoppedOut = popOut }
            onCloseRequested: {
                root.developerConsoleVisible = false
                root.developerConsolePoppedOut = false
            }
        }
    }
    
    // Dialogs
    SearchDialog {
        id: searchDialog
        debugSearchUi: root.debugSearchUi
        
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
        developerConsoleEnabled: root.developerConsoleVisible

        onDeveloperConsoleToggleRequested: function(enabled) {
            root.developerConsoleVisible = enabled
        }
        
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
        id: updateAvailableDialog
        parent: Overlay.overlay
        modal: true
        title: "Update available"
        standardButtons: Dialog.NoButton
        width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 420, 420)

        ColumnLayout {
            width: parent.width
            spacing: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: "A newer Zinc desktop client is available."
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: "Current version: " + AutoUpdater.currentVersion + "\nLatest version: " + AutoUpdater.latestVersion
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Button {
                    text: "Download and install"
                    onClicked: {
                        AutoUpdater.downloadAndInstall()
                        updateAvailableDialog.close()
                    }
                }

                Button {
                    text: "Ask later"
                    onClicked: {
                        AutoUpdater.askLater()
                        updateAvailableDialog.close()
                    }
                }

                Button {
                    text: "Don't ask again"
                    onClicked: {
                        AutoUpdater.ignoreLatestVersion()
                        updateAvailableDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: noUpdateDialog
        parent: Overlay.overlay
        modal: true
        title: AutoUpdater.errorString.length > 0 ? "Update check failed" : "Zinc is up to date"
        standardButtons: Dialog.Ok
        width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 380, 380)

        Text {
            width: parent.width
            text: AutoUpdater.errorString.length > 0
                  ? AutoUpdater.errorString
                  : "Current version: " + AutoUpdater.currentVersion
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }
    }

    Connections {
        target: AutoUpdater

        function onUpdateReady(manual) {
            updateAvailableDialog.open()
        }

        function onUpdateCheckCompleted(manual) {
            if (manual && !AutoUpdater.updateAvailable) {
                noUpdateDialog.open()
            }
        }
    }

    Dialog {
        id: repairRequiredDialog
        parent: Overlay.overlay
        modal: true
        title: titleText
        standardButtons: Dialog.NoButton

        property string pairedDeviceId: ""
        property string titleText: "Re-pair Required"
        property string details: ""
        property bool canRemovePairing: false
        property string suggestedWorkspaceName: ""

        onClosed: {
            pairedDeviceId = ""
            titleText = "Re-pair Required"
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
        root.restorePageTreeSidebarWidth()
        if (DataStore) {
            DataStore.initialize()
        }
        if (DataStore && DataStore.editorMode) {
            root.editorMode = DataStore.editorMode()
        }
        if (DataStore && DataStore.editorFullWidth) {
            root.editorFullWidth = DataStore.editorFullWidth()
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
        if (!isMobile && AutoUpdater.supported && Qt.application.name !== "zinc_qml_tests") {
            scheduleLater(function() { AutoUpdater.checkForUpdates(false) })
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

    function persistEditorFullWidth(enabled) {
        root.editorFullWidth = !!enabled
        if (DataStore && DataStore.setEditorFullWidth) {
            DataStore.setEditorFullWidth(root.editorFullWidth)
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

    function focusActiveEditor() {
        if (root.editorMode === 1) {
            if (markdownEditor && markdownEditor.focusContent) {
                markdownEditor.focusContent()
            }
            return
        }
        if (blockEditor && blockEditor.focusContent) {
            blockEditor.focusContent()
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

        if (DataStore && DataStore.setLastViewedPageId) {
            DataStore.setLastViewedPageId(id)
        }
        root.currentPage = root.currentPageFromPage(page, id)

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
            return root.currentPageFromPage(historyCandidate, historyCandidate.pageId)
        }
        const pages = DataStore.getAllPages()
        if (!pages || pages.length === 0) return null
        const startupId = DataStore.resolveStartupPageId ? DataStore.resolveStartupPageId(pages) : ""
        const fallbackId = startupId && startupId !== "" ? startupId : (pages[0].pageId || "")
        if (!fallbackId || fallbackId === "") return null
        const page = DataStore.getPage ? DataStore.getPage(fallbackId) : null
        return root.currentPageFromPage(page, fallbackId)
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
                if (refreshed && refreshed.title !== undefined &&
                    (refreshed.title !== root.currentPage.title ||
                     refreshed.icon !== root.currentPage.icon ||
                     refreshed.createdAt !== root.currentPage.createdAt ||
                     refreshed.updatedAt !== root.currentPage.updatedAt)) {
                    root.currentPage = root.currentPageFromPage(refreshed, root.currentPage.id)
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
                root.requestMobilePagesListRefresh()
            }
            if (root.debugSyncUi && t0 > 0) {
                console.log("SYNC_PROFILE: onPagesChanged total_ms=", Date.now() - t0)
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
            root.scheduleOutgoingSnapshot()
        }

        function onNotebooksChanged() {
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
            repairRequiredDialog.titleText = "Re-pair Required"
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
            repairRequiredDialog.titleText = "Re-pair Required"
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

        function onPeerSchemaMismatch(deviceId, remoteDbSchemaVersion, localDbSchemaVersion, deviceName, host, port) {
            console.log("SYNCUI: peerSchemaMismatch", deviceId, remoteDbSchemaVersion, localDbSchemaVersion, deviceName, host, port)
            if (!deviceId || deviceId === "") return
            blockedReconnectUntilByDeviceId[deviceId] = Date.now() + 60000

            const promptedUntil = repairPromptedUntilByDeviceId[deviceId]
            if (promptedUntil && Date.now() < promptedUntil) return
            repairPromptedUntilByDeviceId[deviceId] = Date.now() + 60000

            repairRequiredDialog.pairedDeviceId = deviceId
            repairRequiredDialog.titleText = "Sync Blocked"
            repairRequiredDialog.canRemovePairing = false
            repairRequiredDialog.suggestedWorkspaceName = ""
            repairRequiredDialog.details =
                "Sync was blocked because the database schema versions do not match.\n\n" +
                "Peer: " + deviceId + (deviceName ? (" (" + deviceName + ")") : "") + "\n" +
                "Peer schema: v" + remoteDbSchemaVersion + "\n" +
                "This schema: v" + localDbSchemaVersion + "\n" +
                "Endpoint: " + (host || "unknown") + ":" + (port || 0) + "\n\n" +
                "Update both devices to compatible Zinc versions before syncing."
            repairRequiredDialog.open()
        }

        function onPeerClientVersionMismatch(deviceId, remoteClientVersion, localClientVersion, deviceName, host, port) {
            console.log("SYNCUI: peerClientVersionMismatch", deviceId, remoteClientVersion, localClientVersion, deviceName, host, port)
            if (!deviceId || deviceId === "") return
            const promptKey = "client-version:" + deviceId
            const promptedUntil = repairPromptedUntilByDeviceId[promptKey]
            if (promptedUntil && Date.now() < promptedUntil) return
            repairPromptedUntilByDeviceId[promptKey] = Date.now() + 60000

            repairRequiredDialog.pairedDeviceId = ""
            repairRequiredDialog.titleText = "Sync Warning"
            repairRequiredDialog.canRemovePairing = false
            repairRequiredDialog.suggestedWorkspaceName = ""
            repairRequiredDialog.details =
                "The connected devices are running different Zinc versions. Sync will continue, but behavior may differ.\n\n" +
                "Peer: " + deviceId + (deviceName ? (" (" + deviceName + ")") : "") + "\n" +
                "Peer version: " + (remoteClientVersion || "unknown") + "\n" +
                "This version: " + (localClientVersion || "unknown") + "\n" +
                "Endpoint: " + (host || "unknown") + ":" + (port || 0)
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

    function scheduleOutgoingSnapshot() {
        if (appSyncController && appSyncController.notifyLocalContentChanged) {
            appSyncController.notifyLocalContentChanged()
        }
    }

    function requestManualSync() {
        tryStartSync()
        if (root.debugSyncUi) console.log("SYNCUI: requestManualSync()")
        if (appSyncController && appSyncController.requestManualSync) {
            appSyncController.requestManualSync()
        }
    }

    Connections {
        target: SyncPreferences

        function onAutoSyncEnabledChanged() {
            if (!SyncPreferences.autoSyncEnabled) {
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
        root.persistPageTreeSidebarWidth()
        root.persistWindowGeometry()
        uiLayoutSettings.sync()
        windowPositionSettings.sync()
    }
}
