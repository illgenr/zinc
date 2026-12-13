import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import zinc
import Zinc 1.0
import "components"
import "dialogs"
import "dialogs/settings" as SettingsPages
import "sync/ConflictQueue.js" as ConflictQueue
import "sync/PairingLogic.js" as PairingLogic
import "components/Placeholders.js" as Placeholders
import "components/MobileBack.js" as MobileBack

ApplicationWindow {
    id: root
    

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        const generation = root.workspaceUiGeneration
        Qt.callLater(() => { if (root && generation === root.workspaceUiGeneration) callback() })
    }
    width: 1200
    height: 800
    minimumWidth: 400
    minimumHeight: 600
    visible: true
    //: window title; %1 is the page title
    title: currentPage ? qsTr("%1 - Zinc").arg(root.currentPageDisplayTitle()) : "Zinc" // i18n-ignore: product name
    color: ThemeManager.background
    
    property var currentPage: null
    // Set by WindowManager: the process's sync session, shared by every main window. A Main made on
    // its own (tests) leaves it null and uses ownSyncController.
    property QtObject sharedSyncController: null
    readonly property QtObject appSyncController: sharedSyncController ? sharedSyncController : ownSyncController
    // True for the one window that runs app-wide work: starting sync and reconnecting, peer prompts,
    // update checks, and saving the window and editor tab layout. WindowManager hands it on when
    // that window closes.
    property bool hostsAppServices: true
    // The page a New Window opens on: the page shown in the window it was opened from.
    property string initialPageId: ""
    // With several main windows, app-wide shortcuts fire only in the window the user is in
    // (two enabled application shortcuts with one key would cancel each other out).
    property bool poppedEditorWindowActive: false
    readonly property bool shortcutWindowActive: WindowManager.windowCount <= 1 || root.active
        || root.poppedEditorWindowActive || developerConsoleWindow.active
    property bool workspaceChanging: false
    property int workspaceUiGeneration: 0
    property string workspaceError: typeof workspaceStartupError !== "undefined" ? workspaceStartupError : ""
    property var pendingTitleEdits: ({})

    FolderDialog {
        id: workspacePicker
        title: qsTr("Open Workspace")
        onAccepted: root.openWorkspace(selectedFolder)
    }
    header: Column {
        width: root.width
        Label {
            objectName: "workspaceErrorLabel"
            width: parent.width
            visible: text.length > 0
            text: root.workspaceError
            color: ThemeManager.danger
            wrapMode: Text.Wrap
        }
    }
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !root.databaseActive
        color: ThemeManager.background
        Column {
            anchors.centerIn: parent
            spacing: ThemeManager.spacingSmall
            Label { text: qsTr("No workspace open"); color: ThemeManager.text }
            Button {
                objectName: "closedWorkspaceOpenButton"
                text: qsTr("Open Workspace…")
                palette.button: ThemeManager.surface
                palette.buttonText: ThemeManager.text
                onClicked: workspacePicker.open()
            }
            Button {
                text: qsTr("Settings")
                palette.button: ThemeManager.surface
                palette.buttonText: ThemeManager.text
                onClicked: settingsDialog.open()
            }
        }
    }
    property var pendingShareTarget: null
    property bool sidebarCollapsed: false

    function focusInPageTree() {
        let item = root.activeFocusItem
        while (item && item !== sidebar) item = item.parent
        return !!item
    }

    function autoHideUnfocusedPageTree() {
        if (root.isMobile || !GeneralPreferences.autoHidePageTree || pageTree.interactionPopupVisible) return
        if (!root.focusInPageTree()) root.sidebarCollapsed = true
    }

    // Ctrl+E moves focus between the page tree and the editor. It only hides the tree when auto-hide is on;
    // the toggle-sidebar shortcut hides it otherwise.
    function togglePageTreeFocus() {
        if (root.focusInPageTree()) {
            if (GeneralPreferences.autoHidePageTree) root.sidebarCollapsed = true
            root.focusActiveEditor()
            return
        }
        root.sidebarCollapsed = false
        pageTree.focusTree()
    }

    onActiveFocusItemChanged: root.scheduleLater(root.autoHideUnfocusedPageTree)

    Connections {
        target: GeneralPreferences
        function onAutoHidePageTreeChanged() { root.scheduleLater(root.autoHideUnfocusedPageTree) }
    }
    property bool sidebarActionsCollapsed: false
    property bool pageGraphVisible: false
    property bool debugSidebarResizeLogging: false
    property bool mobileSidebarActionsCollapsed: false
    property bool mobileSharedOnly: false
    property var mobilePagesList: []  // Reactive list for mobile
    property bool mobilePagesListRefreshDeferred: false
    property bool startupPageAppliedDesktop: false
    property bool startupPageAppliedMobile: false
    // The first return from the startup editor scrolls the mobile tree to the open page.
    property bool mobilePageTreeRevealPending: false
    property var pendingStartupCursorHint: null
    property int pendingSearchBlockIndex: -1
    property string pendingSearchBlockId: ""
    readonly property bool debugSearchUi: developerConsoleController.debugSearchUi
    readonly property bool debugUi: developerConsoleController.debugUi
    readonly property bool debugSyncUi: developerConsoleController.debugSyncUi
    property var pendingCursorPersist: null
    LazyPopup {
        id: desktopPageHistory
        parentItem: root.contentItem
        component: Component {
            PageHistoryView {
                objectName: "desktopPageHistory"
                pageId: root.currentPage ? root.currentPage.id : ""
            }
        }
    }

    property int editorMode: 0 // 0=hybrid, 1=plaintext markdown

    // Extension commands from the Zinc menu run on the active editor, with the selection captured
    // when the menu opened ({editor, target}); see ExtensionCommandController.
    property var extensionMenuTarget: ({ editor: null, target: null })
    function captureExtensionMenuTarget() {
        const editor = root.editorMode === 0 ? root.blockEditor : root.markdownEditor
        extensionMenuTarget = editor && editor.captureExtensionTarget
            ? { editor: editor, target: editor.captureExtensionTarget() }
            : { editor: null, target: null }
    }
    // Toolbar buttons, status items and panel buttons: the active editor's selection is captured
    // when they are clicked.
    function runExtensionFromChrome(packageId, commandId) {
        root.captureExtensionMenuTarget()
        return root.runExtensionMenuCommand(packageId, commandId)
    }
    function runExtensionMenuCommand(packageId, commandId) {
        const captured = extensionMenuTarget
        if (!captured.editor) return false
        return captured.editor.runExtensionCommand(packageId, commandId, captured.target)
    }
    function openExtensionsSettings() {
        settingsDialog.open()
        if (settingsDialog.item && settingsDialog.item.openExtensionsTab) settingsDialog.item.openExtensionsTab()
    }
    property var fullWidthPageIds: ({})
    readonly property var blockEditor: desktopBlockEditorCache.activeEditor
    readonly property var markdownEditor: desktopMarkdownEditorCache.activeEditor
    property var editorCursorStates: ({})
    property bool restoredEditorTabsReady: false
    property var editorTabs: []
    onEditorTabsChanged: replTabCloseTimer.restart()
    property var closedEditorTabs: []

    // Scheme REPL sessions belong to an open tab (plan/scheme-repl.md): they survive switching
    // tabs, popping a tab out and editor rebuilds, and end when the tab (or this window) closes.
    // A short timer lets a tab that moves between the main and a popped-out list settle first.
    property var _replKnownTabIds: []
    SchemeReplController { id: replTabOwners }
    Timer {
        id: replTabCloseTimer
        interval: 100
        onTriggered: {
            const open = (root.editorTabs || []).map(tab => tab.tabId)
            for (const win of (root.poppedEditorTabs || [])) {
                for (const tab of ((win && win.tabs) || [])) open.push(tab.tabId)
            }
            for (const tabId of root._replKnownTabIds) {
                if (open.indexOf(tabId) < 0) replTabOwners.releaseTab(tabId)
            }
            root._replKnownTabIds = open
        }
    }
    Component.onDestruction: {
        if (root.hostsAppServices) LiveDocuments.unregisterNavigationHost(root)
        for (const tabId of root._replKnownTabIds) replTabOwners.releaseTab(tabId)
    }
    property string activeEditorTabId: ""
    property var poppedEditorTabs: []
    onPoppedEditorTabsChanged: {
        replTabCloseTimer.restart()
        const ids = root.poppedEditorTabs.map(window => window.windowId)
        const retained = []
        for (let i = poppedEditorWindowModel.count - 1; i >= 0; --i) {
            const id = poppedEditorWindowModel.get(i).windowId
            if (ids.indexOf(id) < 0) poppedEditorWindowModel.remove(i)
            else retained.push(id)
        }
        for (const id of ids) {
            if (retained.indexOf(id) < 0) poppedEditorWindowModel.append({ windowId: id })
        }
        root.poppedEditorRevision += 1
    }
    readonly property bool editorTabsVisible: root.editorTabs.length >= 2
    readonly property bool shouldShowEditorTabDropTarget: root.editorTabsVisible || root.poppedEditorTabs.length > 0
    readonly property int editorTabDragThresholdPx: 8
    property string draggingEditorTabId: ""
    property string draggingEditorTabTitle: ""
    property string draggingEditorTabIcon: "📄"
    property int draggingEditorTabOriginalIndex: -1
    property bool mainEditorTabDropHandled: false
    property int poppedEditorRevision: 0
    property var poppedEditorWindowGeometry: ({})
    property var poppedEditorWindowGlobalBounds: ({})
    property var poppedEditorWindowObjects: ({})
    property string activeSecondaryEditorWindowId: ""
    property bool editorTabLayoutRestored: false
    property var mobileEditorPageItem: null
    property var mobileFilesPane: null
    readonly property var activeFilesPane: isMobile ? mobileFilesPane : desktopFiles
    property var mobilePageTreeItem: null
    property bool developerConsoleVisible: false
    property bool developerConsolePoppedOut: false
    property var editorTabHistoryById: ({})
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
            title: page.title || Placeholders.untitledPage,
            icon: page.icon || "📄",
            notebookId: page.notebookId || "",
            isReadOnly: !!page.isReadOnly,
            isIncomingSharedPage: !!page.isIncomingSharedPage,
            shareState: page.shareState || "local",
            shareAccessMode: page.shareAccessMode || "",
            shareOwnerName: page.shareOwnerName || "",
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
                title: root.currentPage.title || Placeholders.untitledPage,
                icon: nextIcon,
                notebookId: root.currentPage.notebookId || "",
                isReadOnly: !!root.currentPage.isReadOnly,
                isIncomingSharedPage: !!root.currentPage.isIncomingSharedPage,
                shareState: root.currentPage.shareState || "local",
                shareAccessMode: root.currentPage.shareAccessMode || "",
                shareOwnerName: root.currentPage.shareOwnerName || "",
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

    function editorTabDragThresholdReached(mouseArea, mouse) {
        const dx = mouse.x - mouseArea.pressX
        const dy = mouse.y - mouseArea.pressY
        return (dx * dx + dy * dy) >= root.editorTabDragThresholdPx * root.editorTabDragThresholdPx
    }

    function editorTabInsertIndexAtX(tabRow, localX) {
        const children = tabRow ? (tabRow.children || []) : []
        let index = 0
        for (let i = 0; i < children.length; i++) {
            const child = children[i]
            if (!child || child.objectName !== "editorTabDelegate" || !child.visible) continue
            if (child.width <= 0) continue
            if (localX < child.x + child.width / 2) return index
            index += 1
        }
        return index
    }

    function currentCursorGlobalPoint(fallbackItem, fallbackX, fallbackY) {
        if (editorPointerController && editorPointerController.cursorGlobalPosition) {
            const pos = editorPointerController.cursorGlobalPosition()
            if (pos) return ({ x: pos.x, y: pos.y })
        }
        return fallbackItem ? fallbackItem.mapToGlobal(fallbackX, fallbackY) : ({ x: 0, y: 0 })
    }

    function previewMainEditorTabDrop(tabId, tabRow, localX) {
        return root.moveMainEditorTabToIndex(tabId, root.editorTabInsertIndexAtX(tabRow, localX))
    }

    function debugUiLog() {
        if (!root.debugUi) return
        console.log.apply(console, ["DEBUG_UI:"].concat(Array.prototype.slice.call(arguments)))
    }

    function rememberPoppedEditorWindowGeometry(windowId, x, y, width, height) {
        if (!windowId || windowId === "") return
        const next = Object.assign({}, root.poppedEditorWindowGeometry || {})
        next[windowId] = { x: x, y: y, width: width, height: height }
        root.poppedEditorWindowGeometry = next
    }

    function rememberPoppedEditorWindowGlobalBounds(windowId, x, y, width, height) {
        if (!windowId || windowId === "") return
        const next = Object.assign({}, root.poppedEditorWindowGlobalBounds || {})
        next[windowId] = { x: x, y: y, width: width, height: height }
        root.poppedEditorWindowGlobalBounds = next
    }

    function rememberPoppedEditorWindowObject(windowId, windowObject) {
        if (!windowId || windowId === "") return
        const next = Object.assign({}, root.poppedEditorWindowObjects || {})
        if (windowObject) next[windowId] = windowObject
        else delete next[windowId]
        root.poppedEditorWindowObjects = next
    }

    function poppedEditorWindowGeometryFor(windowId) {
        const values = root.poppedEditorWindowGeometry || {}
        return values[windowId] || ({ width: 900, height: 640 })
    }

    function resetMainEditorTabDrag() {
        root.draggingEditorTabId = ""
        root.draggingEditorTabTitle = ""
        root.draggingEditorTabIcon = "📄"
        root.draggingEditorTabOriginalIndex = -1
        root.mainEditorTabDropHandled = false
        if (typeof editorTabDragProxy === "undefined" || !editorTabDragProxy) return
        editorTabDragProxy.dragTabId = ""
        editorTabDragProxy.dragTitle = ""
        editorTabDragProxy.dragIcon = "📄"
    }

    function beginMainEditorTabDrag(tabId, title) {
        if (root.draggingEditorTabId !== "") return false
        root.draggingEditorTabId = tabId
        root.draggingEditorTabTitle = title
        root.draggingEditorTabOriginalIndex = root.indexOfEditorTab(root.editorTabs || [], tabId)
        root.mainEditorTabDropHandled = false
        root.debugUiLog("main tab picked up", title)
        return true
    }

    function finishMainEditorTabDrag(tabId, title, insideTabBar, insertIndex) {
        if (!tabId || tabId === "") {
            root.resetMainEditorTabDrag()
            return false
        }
        if (root.mainEditorTabDropHandled) {
            root.resetMainEditorTabDrag()
            return true
        }
        if (!insideTabBar) {
            root.debugUiLog("main tab popped out", title)
            const popped = root.popOutEditorTab(tabId)
            root.resetMainEditorTabDrag()
            return popped
        }
        const beforeIndex = root.indexOfEditorTab(root.editorTabs || [], tabId)
        const moved = root.moveMainEditorTabToIndex(tabId, insertIndex)
        const afterIndex = root.indexOfEditorTab(root.editorTabs || [], tabId)
        if (moved) {
            root.debugUiLog("main tab moved", title, "from", beforeIndex, "to", afterIndex)
        } else {
            root.debugUiLog("main tab returned", title)
        }
        root.resetMainEditorTabDrag()
        return true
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

    // Idle in a window that shares the process's session (WindowManager drives that one's pairing state).
    SyncController {
        id: ownSyncController
        objectName: "ownSyncController"
        dataStore: root.sharedSyncController ? null : DataStore
        applyIncomingEnabled: !(pairingDialog && pairingDialog.visible)
        localAutoSyncEnabled: SyncPreferences.autoSyncEnabled
        pairingFlowActive: root.pairingFlowActive
    }

    Binding {
        target: root.sharedSyncController
        property: "localAutoSyncEnabled"
        value: SyncPreferences.autoSyncEnabled
        when: root.sharedSyncController !== null && root.hostsAppServices
        restoreMode: Binding.RestoreNone
    }

    Connections {
        target: root.appSyncController

        function onError(message) {
            // Includes a line per failed retry of every unreachable peer; the UI surfaces errors itself.
            if (root.debugSyncUi) console.log("SYNC: error", message)
        }
        function onApplyingIncomingSnapshotsChanged() {
            if (!appSyncController.applyingIncomingSnapshots) root.startupSyncPending = false
        }
        function onSyncingChanged() {
            console.log("SYNC: syncing=", appSyncController.syncing, "peerCount=", appSyncController.peerCount)
            if (!appSyncController.syncing) root.startupSyncPending = false
        }
    }

    onHostsAppServicesChanged: {
        if (!root.hostsAppServices) return
        // Taking over from a closed window: keep the session running and save this window's layout.
        root.windowGeometryPersistenceStarted = true
        root.tryStartSync()
    }

    // From launch until the first incoming sync batch is applied (capped), an empty page may
    // still be filling in from another device, so editors show a loading hint over it.
    property bool startupSyncPending: false

    Timer {
        id: startupSyncPendingTimer
        interval: 15000
        onTriggered: root.startupSyncPending = false
    }

    function beginStartupSyncPendingIfPaired() {
        const paired = DataStore && DataStore.getPairedDevices ? DataStore.getPairedDevices() : []
        if (!appSyncController.syncing || !paired || paired.length === 0) return
        root.startupSyncPending = true
        startupSyncPendingTimer.restart()
    }

    DeveloperConsoleController {
        id: developerConsoleController
        dataStore: DataStore
        readWholeLogFile: GeneralPreferences.developerConsoleReadWholeLogFile
        logTailLineCount: GeneralPreferences.developerConsoleLogTailLineCount
    }

    EditorController {
        id: editorPointerController
    }
    
    // Detect mobile (Android) vs desktop
    readonly property bool isMobile: PlatformInfo.os === "android" || PlatformInfo.os === "ios" || width < 600
    readonly property bool isMobilePlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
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

    onActiveChanged: {
        if (active) {
            root.activeSecondaryEditorWindowId = ""
            root.debugUiLog("active editor window", "main")
        }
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
                    DataStore.pageTreeSidebarWidth(ThemeManager.sidebarWidth))
    }

    function capturePageTreeSidebarWidth() {
        if (root.isMobile || root.sidebarCollapsed || !sidebar) return
        root.pageTreeSidebarWidth = root.normalizedPageTreeSidebarWidth(sidebar.width)
    }

    function persistPageTreeSidebarWidth() {
        if (!root.uiLayoutPersistenceEnabled) return
        if (root.isMobilePlatform) return
        root.capturePageTreeSidebarWidth()
        DataStore.setPageTreeSidebarWidth(root.pageTreeSidebarWidth)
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
        const geometry = DataStore.windowGeometry()
        const rawX = geometry.x
        const rawY = geometry.y
        const rawWidth = geometry.width
        const rawHeight = geometry.height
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
        const geometry = { width: root.width, height: root.height }
        if (root.canPersistWindowPosition()) {
            geometry.x = root.x
            geometry.y = root.y
        } else if (root.debugWindowGeometry) {
            console.log("WINDOW_GEOMETRY: persist position skipped for platform plugin=", root.windowPlatformPlugin)
        }
        DataStore.setWindowGeometry(geometry)
    }

    function scheduleWindowGeometryPersist() {
        if (!root.hostsAppServices) return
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
            if (root.workspaceChanging) return
            if (!DataStore || DataStore.schemaVersion >= 0) return
            root.currentPage = null
            root.editorTabHistoryById = ({})
            root.closedEditorTabs = []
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
            root.pruneViewHistoryStacks()
        }
    }
    
    Shortcut {
        id: increaseLayoutSizeShortcut
        enabled: root.visible
        context: Qt.WindowShortcut
        sequences: ShortcutPreferences.increaseLayoutSizeShortcut === "Ctrl++"
            ? ["Ctrl++", "Ctrl+Shift++", "Ctrl+Shift+=", "Ctrl+="]
            : [ShortcutPreferences.increaseLayoutSizeShortcut]
        onActivated: ThemeManager.adjustLayoutSize(1)
    }

    Shortcut {
        id: decreaseLayoutSizeShortcut
        enabled: root.visible
        context: Qt.WindowShortcut
        sequence: ShortcutPreferences.decreaseLayoutSizeShortcut
        onActivated: ThemeManager.adjustLayoutSize(-1)
    }

    // Keyboard shortcuts (desktop)
    Shortcut {
        sequence: ShortcutPreferences.newWindowShortcut
        enabled: WindowManager.supported
        context: Qt.WindowShortcut
        onActivated: WindowManager.openWindow(root)
    }

    Shortcut {
        sequence: ShortcutPreferences.newPageShortcut
        enabled: !isMobile && root.databaseActive
        context: Qt.WindowShortcut
        onActivated: pageTree.createPage("")
    }
    
    Shortcut {
        sequence: ShortcutPreferences.openTodayShortcut
        enabled: root.databaseActive
        context: Qt.WindowShortcut
        onActivated: root.openTodayPage()
    }

    Shortcut {
        sequence: ShortcutPreferences.findShortcut
        enabled: !isMobile && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        onActivated: searchDialog.open()
    }
    
    Shortcut {
        sequence: ShortcutPreferences.toggleSidebarShortcut
        enabled: !isMobile
        onActivated: sidebarCollapsed = !sidebarCollapsed
    }

    Shortcut {
        enabled: !isMobile && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequences: [ShortcutPreferences.focusPageTreeShortcut, "Meta+E"]
        onActivated: root.togglePageTreeFocus()
    }

    LazyPopup {
        id: aboutDialog
        parentItem: root.contentItem
        component: Component { AboutDialog {} }
    }

    LazyPopup {
        id: shortcutsDialog
        parentItem: root.contentItem
        component: Component { ShortcutsDialog {} }
    }

    Shortcut {
        enabled: root.visible && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequences: [ShortcutPreferences.showShortcutHelpShortcut, "Ctrl+?", "Ctrl+Shift+/", "Ctrl+Shift+?"]
        onActivated: shortcutsDialog.open()
        onActivatedAmbiguously: shortcutsDialog.open()
    }

    Shortcut {
        enabled: !isMobile && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.focusDocumentEndShortcut
        onActivated: {
            if (blockEditor && blockEditor.focusDocumentEnd) {
                blockEditor.focusDocumentEnd()
            }
        }
    }

    Shortcut {
        enabled: root.databaseActive && root.currentPage !== null
        context: Qt.WindowShortcut
        sequence: ShortcutPreferences.navigateParentShortcut
        onActivated: root.navigateToParentPage()
    }

    Shortcut {
        enabled: !isMobile && root.canNavigateBackInHistory() && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.navigateBackShortcut
        onActivated: root.navigateBackInHistory()
    }

    Shortcut {
        enabled: !isMobile && root.canNavigateForwardInHistory() && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.navigateForwardShortcut
        onActivated: root.navigateForwardInHistory()
    }

    // Covers the header too; it only takes the side buttons, so everything else passes through.
    MouseHistoryButtons {
        parent: root.contentItem.parent
        anchors.fill: parent
        z: 10000
        enabled: !isMobile
        onBackRequested: root.navigateBackInHistory()
        onForwardRequested: root.navigateForwardInHistory()
    }

    Shortcut {
        enabled: root.databaseActive && root.currentPage !== null && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.openCurrentPageInNewTabShortcut
        onActivated: root.openCurrentPageInActiveWindow()
    }

    Shortcut {
        enabled: root.databaseActive && root.currentPage !== null && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.closeEditorTabShortcut
        onActivated: root.closeActiveEditorTab()
    }

    Shortcut {
        enabled: root.databaseActive && root.closedEditorTabs.length > 0 && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.reopenClosedEditorTabShortcut
        onActivated: root.reopenClosedEditorTab()
    }

    Shortcut {
        enabled: root.databaseActive && root.editorTabs.length > 1 && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.previousEditorTabShortcut
        onActivated: root.cycleEditorTabs(-1)
    }

    Shortcut {
        enabled: root.databaseActive && root.editorTabs.length > 1 && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.nextEditorTabShortcut
        onActivated: root.cycleEditorTabs(1)
    }

    Shortcut {
        enabled: !isMobile && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.openSettingsShortcut
        onActivated: settingsDialog.open()
    }

    Shortcut {
        enabled: root.databaseActive && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: "F12"
        onActivated: developerConsoleVisible = !developerConsoleVisible
    }
    
    signal consoleCommandFocusRequested()

    function focusConsoleCommandInput() {
        if (root.developerConsoleVisible && !root.developerConsolePoppedOut) {
            root.developerConsoleVisible = false
            return
        }
        root.developerConsoleVisible = true
        root.scheduleLater(() => {
            if (root.developerConsolePoppedOut) {
                developerConsoleWindow.raise()
                developerConsoleWindow.requestActivate()
            }
            root.consoleCommandFocusRequested()
        })
    }

    Shortcut {
        enabled: root.databaseActive && root.shortcutWindowActive
        context: Qt.ApplicationShortcut
        sequence: ShortcutPreferences.focusConsoleShortcut
        onActivated: root.focusConsoleCommandInput()
    }

    // Mobile layout using StackView. Built only once the window has used the mobile layout, so
    // desktop sessions don't carry a second page tree and files pane. It is kept after that so an
    // open mobile editor (and its unsaved edits) survives resizing back to desktop width.
    property bool mobileLayoutUsed: isMobile
    onIsMobileChanged: if (isMobile) mobileLayoutUsed = true
    readonly property var mobileStack: mobileStackLoader.item

    Loader {
        id: mobileStackLoader
        anchors.fill: parent
        active: root.mobileLayoutUsed
        visible: isMobile

        sourceComponent: StackView {
            id: mobileStackView
            initialItem: mobileNotesListComponent

            // Handle Android back button
            Keys.onBackPressed: function(event) {
                if (mobileStackView.depth > 1) {
                    root.returnToMobilePages()
                    event.accepted = true
                }
            }

            onDepthChanged: {
                root.flushDeferredMobilePagesListRefreshIfPossible()
                scheduleLater(root.revealCurrentPageInMobileTreeIfPending)
            }
            onBusyChanged: scheduleLater(root.revealCurrentPageInMobileTreeIfPending)
        }
    }
    
    // Mobile notes list page
    Component {
        id: mobileNotesListComponent
        
        Page {
            background: Rectangle { color: ThemeManager.background }
            
            header: ToolBar {
                topPadding: Math.max(1, Math.round(ThemeManager.spacingTiny / 2))
                bottomPadding: topPadding
                
                background: Rectangle { 
                    color: ThemeManager.surface                     
                    anchors.fill: parent
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: ThemeManager.border
                    }
                }
                
                RowLayout {
                    anchors.fill: parent                    
                    
                    ToolButton {
                        id: mobileZincMenuButton
                        objectName: "mobileZincMenuButton"
                        Layout.minimumWidth: 32
                        Layout.maximumWidth: 32
                        Layout.minimumHeight: 32
                        Layout.maximumHeight: 32
                        Layout.alignment: Qt.AlignVCenter
                        Layout.leftMargin: ThemeManager.spacingSmall
                        padding: 0
                        Accessible.name: qsTr("Zinc menu")
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: mobileZincMenuButton.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
                            border.color: ThemeManager.accent
                        }
                        contentItem: Text {
                            text: "Z"
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeLarge
                            font.bold: true
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: zincMenu.popup(mobileZincMenuButton, 0, height)
                    }
                    
                    Text {
                        Layout.fillWidth: true
                        text: mobileSharedOnly ? qsTr("Shared") : qsTr("My Notes")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeXLarge
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                        Layout.alignment: Qt.AlignVCenter
                    }

                    ToolButton {
                        id: mobileSidebarActionsToggleButton
                        objectName: "mobileSidebarActionsToggleButton"
                        Layout.alignment: Qt.AlignVCenter

                        contentItem: Item {
                            implicitWidth: ThemeManager.fontSizeLarge
                            implicitHeight: ThemeManager.fontSizeLarge

                            ChevronIcon {
                                anchors.centerIn: parent
                                direction: mobileSidebarActionsCollapsed ? "down" : "up"
                                pixelSize: ThemeManager.fontSizeLarge
                                color: ThemeManager.text
                            }
                        }

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }

                        ToolTip.visible: pressed
                        ToolTip.text: mobileSidebarActionsCollapsed ? qsTr("Expand actions") : qsTr("Collapse actions")

                        Accessible.name: mobileSidebarActionsCollapsed ? qsTr("Expand actions") : qsTr("Collapse actions")

                        onClicked: mobileSidebarActionsCollapsed = !mobileSidebarActionsCollapsed
                    }

                    SyncButtons {
                        Layout.alignment: Qt.AlignVCenter
                        autoSyncEnabled: SyncPreferences.autoSyncEnabled
                        compact: false
                        onManualSyncRequested: root.requestManualSync()
                        onSettingsRequested: settingsDialog.open()
                    }

                    Text {
                        id: mobileSyncActivityIndicator
                        objectName: "mobileSyncActivityIndicator"
                        visible: appSyncController ? appSyncController.syncActivity : false
                        Layout.alignment: Qt.AlignVCenter
                        text: "↻"
                        color: ThemeManager.textSecondary
                        font.pixelSize: ThemeManager.fontSizeLarge
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter

                        Accessible.name: qsTr("Sync in progress")

                        RotationAnimator on rotation {
                            from: 0
                            to: 360
                            duration: 900
                            loops: Animation.Infinite
                            running: mobileSyncActivityIndicator.visible
                        }
                    }

                    ToolButton {
                        id: mobileCurrentEditorButton
                        objectName: "mobileCurrentEditorButton"
                        enabled: root.currentPage !== null
                        Layout.alignment: Qt.AlignVCenter

                        contentItem: Text {
                            text: "→"
                            color: mobileCurrentEditorButton.enabled ? ThemeManager.text : ThemeManager.textMuted
                            font.pixelSize: 24
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }

                        onClicked: root.openCurrentMobileEditorPage()
                    }
                }
            }
            
            ColumnLayout {
                anchors.fill: parent                                
                spacing: ThemeManager.scaledPadding(4)

                MobileSidebarActions {
                    Layout.fillWidth: true
                    Layout.leftMargin: ThemeManager.scaledPadding(6)
                    Layout.rightMargin: ThemeManager.scaledPadding(6)
                    // Below, the column spacing plus the first tree row's inner padding (transparent
                    // background) already separate the buttons from the titles; mirror that above.
                    Layout.topMargin: ThemeManager.scaledPadding(4) + (mobileFiles.visible ? 0 : ThemeManager.scaledPadding(8))
                    Layout.bottomMargin: 0
                    visible: !mobileSidebarActionsCollapsed

                    sortMode: mobilePageTree.sortMode
                    canCreate: root.databaseActive
                    sharedOnly: mobileSharedOnly

                    // New items are local, so leave the shared-only view to show them.
                    onNewPageRequested: {
                        mobileSharedOnly = false
                        mobilePageTree.createPage("")
                    }
                    onFindRequested: searchDialog.open()
                    onTodayRequested: {
                        mobileSharedOnly = false
                        root.openTodayPage()
                    }
                    onNewNotebookRequested: {
                        mobileSharedOnly = false
                        pageTree.beginNewNotebook()
                    }
                    onSortModeRequested: function(mode) { mobilePageTree.sortMode = mode }
                    onSharedOnlyToggled: mobileSharedOnly = !mobileSharedOnly
                }

                WorkspaceFilesPane {
                    id: mobileFiles
                    syncController: appSyncController
                    objectName: "mobileWorkspaceFiles"
                    Layout.fillWidth: true
                    Component.onCompleted: root.mobileFilesPane = mobileFiles
                    Component.onDestruction: if (root.mobileFilesPane === mobileFiles) root.mobileFilesPane = null
                    onOperationStarted: root.workspaceError = ""
                }
                // Notes list
                PageTree {
                    id: mobilePageTree
                    objectName: "mobilePageTree"
                    Component.onCompleted: root.mobilePageTreeItem = mobilePageTree
                    Component.onDestruction: if (root.mobilePageTreeItem === mobilePageTree) root.mobilePageTreeItem = null
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    filesController: mobileFiles
                    debugUi: root.debugUi
                    debugSyncUi: root.debugSyncUi
                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                    showNewPageButton: false
                    showNewNotebookButton: false
                    showSortButton: false
                    showExpandArrowsAlways: true
                    sharedOnly: mobileSharedOnly
                    actionsAlwaysVisible: true
                    actionButtonSize: ThemeManager.mobileControlHeight
                    activateOnSingleTap: false
                    deferStorageReloads: root.isMobile && !!mobileStack && mobileStack.depth > 1

                    onNewNotebookRequested: mobilePageTree.beginNewNotebook()

                    onCreatedPageSelected: function(pageId) {
                        scheduleLater(() => {
                            if (root.currentPage && root.currentPage.id === pageId) root.focusActiveEditor("title")
                        })
                    }

                    onPageSelected: function(pageId, title) {
                        root.navigateToPage(pageId, {
                            recordHistory: true,
                            syncSelection: false,
                            openMobileEditor: true
                        })
                    }

                    onOpenPageInNewTabRequested: function(pageId) {
                        root.openPageInNewTab(pageId)
                    }

                    onSharePageRequested: function(pageId, title) {
                        root.openShareDialog("page", pageId, title)
                    }

                    onShareNotebookRequested: function(notebookId, title) {
                        root.openShareDialog("notebook", notebookId, title)
                    }

                    onSharedWithPageRequested: function(pageId, title) {
                        root.openSharedWithDialog("page", pageId, title)
                    }

                    onSharedWithNotebookRequested: function(notebookId, title) {
                        root.openSharedWithDialog("notebook", notebookId, title)
                    }
                }

                Connections {
                    target: mobilePageTree
                    function onPagesChanged() {
                        root.applyStartupPageMobile()
                    }
                }
            }

            DragHandler {
                id: mobileNotesListEditorSwipeHandler
                objectName: "mobileNotesListEditorSwipeHandler"
                target: null
                enabled: root.currentPage !== null
                acceptedDevices: PointerDevice.TouchScreen | PointerDevice.TouchPad
                xAxis.enabled: true
                yAxis.enabled: false
                readonly property real minimumSwipeDistance: 80

                onActiveChanged: {
                    if (active) return
                    const dx = centroid.position.x - centroid.pressPosition.x
                    const dy = centroid.position.y - centroid.pressPosition.y
                    if (dx <= -minimumSwipeDistance && Math.abs(dx) > Math.abs(dy) * 1.5) {
                        root.openCurrentMobileEditorPage()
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
                        mobileSharedOnly = false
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
            id: mobileEditorPage
            readonly property var editorCaches: [mobileEditorCache]
            readonly property var mobileBlockEditor: mobileEditorCache.activeEditor
            background: Rectangle { color: ThemeManager.background }

            function focusEditorContent(target) {
                if (target === "title") mobileBlockEditor.focusTitleAtEnd()
                else mobileBlockEditor.focusContent(target === "content")
            }

            function loadPageInMobileEditor(pageId) {
                if (!pageId || pageId === "") return false
                if (mobileEditorCache) {
                    mobileEditorCache.loadPage(pageId)
                    return true
                }
                return false
            }

            Component.onCompleted: root.mobileEditorPageItem = mobileEditorPage
            Component.onDestruction: if (root.mobileEditorPageItem === mobileEditorPage) root.mobileEditorPageItem = null

            Connections {
                target: root
                function onCurrentPageChanged() {
                    if (root.currentPage && root.currentPage.id) {
                        mobileEditorPage.loadPageInMobileEditor(root.currentPage.id)
                    }
                }
            }
            
            header: ToolBar {
                topPadding: Math.max(1, Math.round(ThemeManager.spacingTiny / 2))
                bottomPadding: topPadding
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
                    //anchors.margins: ThemeManager.spacingSmall
                    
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
                        onClicked: root.returnToMobilePages()
                    }
                    
                    Text {
                        Layout.fillWidth: true
                        text: root.currentPage ? (root.currentPageIcon() + " " + root.currentPageDisplayTitle()) : "📄 " + qsTr("Note")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeLarge
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }

                    ToolButton {
                        id: mobileEditorSettingsButton
                        objectName: "mobileEditorSettingsButton"

                        contentItem: Text {
                            text: "⚙"
                            color: ThemeManager.text
                            font.pixelSize: 20
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }

                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }

                        onClicked: settingsDialog.open()
                    }
                    
                    ToolButton {
                        objectName: "mobileEditorHistoryBackButton"
                        text: "←"
                        enabled: root.databaseActive && root.currentPage !== null && root.canNavigateBackInHistory()
                        Accessible.name: qsTr("Back")
                        contentItem: Text {
                            text: parent.text
                            color: parent.enabled ? ThemeManager.text : ThemeManager.textSecondary
                            font.pixelSize: 20
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }
                        onClicked: root.navigateBackInHistory()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Back")
                    }

                    ToolButton {
                        objectName: "mobileEditorHistoryForwardButton"
                        text: "→"
                        enabled: root.databaseActive && root.currentPage !== null && root.canNavigateForwardInHistory()
                        Accessible.name: qsTr("Forward")
                        contentItem: Text {
                            text: parent.text
                            color: parent.enabled ? ThemeManager.text : ThemeManager.textSecondary
                            font.pixelSize: 20
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                        }
                        onClicked: root.navigateForwardInHistory()
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Forward")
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

                            TableDesignatorsMenu {
                                pageId: root.currentPage ? root.currentPage.id : ""
                            }

                            MenuItem {
                                objectName: "mobileEditorFormattingBarMenuItem"
                                text: ThemeManager.mobileFormattingBarHidden
                                    ? qsTr("Show formatting bar") : qsTr("Hide formatting bar")
                                enabled: root.editorMode === 0 && !root.pageGraphVisible
                                onTriggered: ThemeManager.mobileFormattingBarHidden = !ThemeManager.mobileFormattingBarHidden
                            }

                            MenuItem {
                                objectName: "mobileEditorFullWidthMenuItem"
                                text: qsTr("Full-width view")
                                checkable: true
                                enabled: root.canSetPageFullWidth(root.currentPage ? root.currentPage.id : "")
                                checked: root.pageFullWidth(root.currentPage ? root.currentPage.id : "")
                                onTriggered: root.togglePageFullWidth(root.currentPage ? root.currentPage.id : "")
                            }

                            MenuItem {
                                objectName: "mobileEditorOpenTabMenuItem"
                                text: qsTr("New tab")
                                enabled: root.currentPage !== null
                                onTriggered: root.openCurrentPageInNewTab()
                            }

                            MenuItem {
                                objectName: "mobileEditorSharePageMenuItem"
                                text: qsTr("Share Page")
                                enabled: root.currentPage !== null
                                onTriggered: root.openShareDialog("page",
                                                                  root.currentPage ? root.currentPage.id : "",
                                                                  root.currentPage ? root.currentPage.title : "")
                            }

                            MenuItem {
                                objectName: "mobileEditorSharedWithMenuItem"
                                text: qsTr("Shared With…")
                                enabled: root.currentPage !== null
                                onTriggered: root.openSharedWithDialog(
                                                 "page",
                                                 root.currentPage ? root.currentPage.id : "",
                                                 root.currentPage ? root.currentPage.title : "")
                            }
                        }
                    }
                }
            }
            
            ColumnLayout {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: mobileDeveloperConsole.visible ? mobileDeveloperConsole.top : parent.bottom
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: root.editorTabsVisible ? mobileEditorTabFlow.implicitHeight + Math.max(1, Math.round(ThemeManager.spacingTiny / 2)) * 2 : 0
                    Layout.maximumHeight: Layout.preferredHeight
                    visible: root.editorTabsVisible
                    color: ThemeManager.surface
                    border.width: 1
                    border.color: ThemeManager.border

                    ScrollableTabStrip {
                        id: mobileTabStrip
                        anchors.fill: parent
                        anchors.margins: ThemeManager.spacingSmall
                        anchors.topMargin: Math.max(1, Math.round(ThemeManager.spacingTiny / 2))
                        anchors.bottomMargin: anchors.topMargin
                        tabRow: mobileEditorTabFlow
                        activeTabId: root.activeEditorTabId

                        Row {
                            id: mobileEditorTabFlow
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 0

                            Repeater {
                                model: root.editorTabs

                                delegate: Rectangle {
                                    property string tabId: modelData.tabId
                                    width: Math.min(220, mobileTabStrip.maximumTabWidth, mobileTabRow.implicitWidth + ThemeManager.spacingSmall / 2)
                                    height: 34
                                    radius: ThemeManager.radiusSmall
                                    color: modelData.tabId === root.activeEditorTabId ? ThemeManager.surfaceActive : ThemeManager.background
                                    border.width: 1
                                    border.color: modelData.tabId === root.activeEditorTabId ? ThemeManager.accent : ThemeManager.border

    	                                RowLayout {
    	                                    id: mobileTabRow
                                            z: 2
    	                                    anchors.fill: parent
    	                                    anchors.leftMargin: ThemeManager.spacingSmall / 2
    	                                    anchors.rightMargin: 0
                                        spacing: 0

                                        Text {
                                            Layout.fillWidth: true
                                            text: root.pageTitleLabel(modelData.pageId, modelData.title)
                                            color: ThemeManager.text
                                            elide: Text.ElideRight
                                            font.pixelSize: ThemeManager.fontSizeSmall
                                        }

                                        ToolButton {
                                            width: 24
                                            height: 24
                                            text: "×"
                                            contentItem: Text {
                                                text: parent.text
                                                color: ThemeManager.textSecondary
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                            }
                                            background: Rectangle {
                                                radius: ThemeManager.radiusSmall
                                                color: parent.hovered ? ThemeManager.surfaceHover : "transparent"
                                            }
                                            onClicked: root.closeEditorTab(modelData.tabId)
                                        }
                                    }

    	                                MouseArea {
                                            z: 1
    	                                    anchors.fill: parent
    	                                    acceptedButtons: Qt.LeftButton
    	                                    onClicked: root.activateEditorTab(modelData.tabId)
                                    }
                                }
                            }
                        }
                    }
                }

                EditorTabCache {
                    id: mobileEditorCache
                    workspaceChanging: root.workspaceChanging
                    startupWarmupEnabled: root.restoredEditorTabsReady
                    enabled: root.databaseActive
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    tabs: root.editorTabs
                    activeTabId: root.activeEditorTabId
                    currentPage: root.currentPage
                    Component.onCompleted: {
                        if (root.currentPage) {
                            mobileEditorCache.loadPage(root.currentPage.id)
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

                    editorComponent: Component {
                        BlockEditor {
                            onExtensionSettingsRequested: root.openExtensionsSettings()
                            filesController: root.activeFilesPane
                            id: mobileBlockEditor
                            property var tabPage: null
                            cursorStates: root.editorCursorStates
                            anchors.fill: parent
                            enabled: root.databaseActive
                            readOnly: tabPage ? !!tabPage.isReadOnly : false
                            pageTitle: tabPage ? root.displayPageTitle(tabPage.id, tabPage.title) : ""
                            pageIcon: (tabPage && tabPage.icon ? tabPage.icon : "📄")
                            pageCreatedAt: tabPage ? (tabPage.createdAt || "") : ""
                            pageUpdatedAt: tabPage ? (tabPage.updatedAt || "") : ""
                            availablePages: pageTree.getAllPages()
                            templatePagesProvider: () => pageTree.templatePages()
                            realtimeSyncEnabled: root.bothAutoSyncEnabled
                            peerSyncConnected: root.peerSyncConnected
                            contentLoadingHint: root.startupSyncPending
                            debugSyncUi: root.debugSyncUi
                            debugSearchUi: root.debugSearchUi
                            debugUi: root.debugUi
                            debugKanban: developerConsoleController.debugKanban
                            showRemoteCursor: root.bothAutoSyncEnabled
                            remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                            remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                            remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                            remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                            fullWidth: root.pageFullWidth(tabPage ? tabPage.id : "")

                            onTitleEdited: function(newTitle) {
                                if (tabPage) {
                                    tabPage.title = newTitle
                                    root.previewPageTitleInTrees(tabPage.id, newTitle)
                                    root.localTitlePreviewPageId = tabPage.id
                                    root.localTitlePreviewValue = newTitle
                                    if (root.debugSyncUi) {
                                        console.log("SYNCUI: titleEdited mobile pageId=", tabPage.id,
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
                                root.openPageLink(targetPageId)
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
                                    root.navigateToPage(newId, { focusTarget: "content" })
                                }
                            }

                            onCreateChildPageFromTemplateInlineRequested: function(templatePageId, blockIndex, replaceStart, replaceEnd) {
                                root.createChildPageFromTemplateInline(mobileBlockEditor, templatePageId, blockIndex, replaceStart, replaceEnd)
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
                                    root.navigateToPage(newId, { focusTarget: "content" })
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
                    }
                }
            }

            DeveloperConsolePane {
                id: mobileDeveloperConsole
                Connections {
                    target: root
                    function onConsoleCommandFocusRequested() {
                        if (root.isMobile && !root.developerConsolePoppedOut) mobileDeveloperConsole.focusCommandInput()
                    }
                }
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
    
    Rectangle {
        id: desktopHeader
        objectName: "desktopHeader"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        readonly property int verticalPadding: Math.max(1, Math.round(ThemeManager.spacingTiny / 2))
        height: desktopHeaderRow.implicitHeight + verticalPadding * 2
        visible: !isMobile
        color: ThemeManager.surface

        RowLayout {
            id: desktopHeaderRow
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingSmall
            anchors.topMargin: desktopHeader.verticalPadding
            anchors.bottomMargin: desktopHeader.verticalPadding
            spacing: ThemeManager.spacingSmall

            ToolButton {
                id: zincMenuButton
                objectName: "desktopZincLogo"
                Layout.minimumWidth: 28
                Layout.maximumWidth: 28
                Layout.minimumHeight: 28
                Layout.maximumHeight: 28
                padding: 0
                Layout.alignment: Qt.AlignVCenter
                Accessible.name: qsTr("Zinc menu")
                contentItem: Text {
                    text: "Z"
                    color: "white"
                    font.pixelSize: ThemeManager.fontSizeLarge
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: ThemeManager.radiusSmall
                    color: zincMenuButton.hovered ? ThemeManager.accentHover : ThemeManager.accent
                }
                onClicked: zincMenu.popup(zincMenuButton, 0, height)
                Shortcut {
                    enabled: zincMenuButton.visible && !root.isMobile
                    sequence: ShortcutPreferences.openZincMenuShortcut
                    onActivated: zincMenu.popup(zincMenuButton, 0, zincMenuButton.height)
                }

                Menu {
                    id: zincMenu
                    objectName: "zincMenu"
                    implicitWidth: Math.max(200, zincSettingsMenuItem.implicitWidth + leftPadding + rightPadding)
                    popupType: Popup.Item
                    readonly property QtObject _materialThemeSync: MaterialThemeSync {
                        applyBackground: true
                        targets: [zincMenu, zincWorkspaceMenu, zincFileMenu, zincViewMenu, zincExtensionsMenu, zincHelpMenu]
                    }
                    palette.window: ThemeManager.surface
                    palette.base: ThemeManager.surface
                    palette.button: ThemeManager.surface
                    palette.text: ThemeManager.text
                    palette.windowText: ThemeManager.text
                    palette.buttonText: ThemeManager.text
                    palette.highlight: ThemeManager.surfaceHover
                    palette.highlightedText: ThemeManager.text

                    // View only toggles the formatting bar and page tree, which mobile controls elsewhere.
                    // The Extensions submenu exists only where extensions do (never on mobile). The
                    // editor's selection is captured here, before the menu takes focus.
                    onAboutToShow: {
                        zincExtensionsMenu.syncEntryVisibility(zincMenu)
                        root.captureExtensionMenuTarget()
                        for (let i = 0; i < count; i++) {
                            const entry = itemAt(i)
                            if (!entry || entry.subMenu !== zincViewMenu) continue
                            entry.visible = !root.isMobile
                            entry.height = root.isMobile ? 0 : entry.implicitHeight
                        }
                    }

                    MenuItem {
                        objectName: "zincNewWindowMenuItem"
                        visible: WindowManager.supported
                        height: visible ? implicitHeight : 0
                        text: qsTr("New Window")
                        onTriggered: WindowManager.openWindow(root)
                    }

                    Menu {
                        id: zincWorkspaceMenu
                        title: qsTr("Workspace")
                        MenuItem { text: qsTr("Open Workspace…"); onTriggered: workspacePicker.open() }
                        MenuItem {
                            text: qsTr("Close Workspace")
                            enabled: root.databaseActive && !root.workspaceChanging
                            onTriggered: root.closeWorkspace()
                        }
                    }

                    Menu {
                        id: zincFileMenu
                        objectName: "zincFileMenu"
                        title: qsTr("File")
                        enabled: DataStore.workspaceFolder.toString().length > 0 && !!root.activeFilesPane
                        implicitWidth: Math.max(240, zincAddFolderLinkMenuItem.implicitWidth) + leftPadding + rightPadding
                        MenuItem {
                            objectName: "zincCopyFileMenuItem"
                            text: qsTr("Copy File to Workspace…")
                            enabled: !!root.activeFilesPane && !root.activeFilesPane.filesBusy
                            onTriggered: root.activeFilesPane.showPicker(false)
                        }
                        MenuItem {
                            objectName: "zincCopyFolderMenuItem"
                            text: qsTr("Copy Folder to Workspace…")
                            enabled: !!root.activeFilesPane && !root.activeFilesPane.filesBusy
                            onTriggered: root.activeFilesPane.showPicker(true)
                        }
                        MenuItem {
                            objectName: "zincAddFileLinkMenuItem"
                            readonly property bool available: !root.isMobile || root.activeFilesPane?.linkCapabilityError === ""
                            visible: available
                            height: available ? implicitHeight : 0
                            text: qsTr("Add File Symbolic Link to Workspace…")
                            enabled: root.activeFilesPane?.linkCapabilityError === ""
                            onTriggered: root.activeFilesPane.showPicker(false, true)
                        }
                        MenuItem {
                            id: zincAddFolderLinkMenuItem
                            objectName: "zincAddFolderLinkMenuItem"
                            readonly property bool available: !root.isMobile || root.activeFilesPane?.linkCapabilityError === ""
                            visible: available
                            height: available ? implicitHeight : 0
                            text: qsTr("Add Folder Symbolic Link to Workspace…")
                            enabled: root.activeFilesPane?.linkCapabilityError === ""
                            onTriggered: root.activeFilesPane.showPicker(true, true)
                        }
                        MenuSeparator {}
                        MenuItem {
                            objectName: "zincSendChangesMenuItem"
                            text: qsTr("Sync Files Now")
                            enabled: !!root.activeFilesPane && root.activeFilesPane.canSendChanges
                            onTriggered: root.activeFilesPane.sendChanges()
                        }
                        MenuItem {
                            objectName: "zincRefreshFilesMenuItem"
                            text: qsTr("Refresh Files")
                            enabled: !!root.activeFilesPane && !root.activeFilesPane.filesBusy
                            onTriggered: root.activeFilesPane.refreshFiles()
                        }
                    }

                    Menu {
                        id: zincViewMenu
                        objectName: "zincViewMenu"
                        title: qsTr("View")
                        implicitWidth: Math.max(zincFormattingBarMenuItem.implicitWidth, zincPageTreeMenuItem.implicitWidth)
                            + leftPadding + rightPadding
                        MenuItem {
                            id: zincFormattingBarMenuItem
                            objectName: "zincFormattingBarMenuItem"
                            text: root.blockEditor && root.blockEditor.formattingBarCollapsed
                                ? qsTr("Show formatting bar") : qsTr("Hide formatting bar")
                            enabled: root.editorMode === 0 && !root.pageGraphVisible && !!root.blockEditor
                            contentItem: Text {
                                text: root.menuShortcutLabel(parent.text, ShortcutPreferences.toggleFormatBarShortcut)
                                font: parent.font
                                color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
                            }
                            onTriggered: root.blockEditor.formattingBarCollapsed = !root.blockEditor.formattingBarCollapsed
                        }
                        MenuItem {
                            id: zincPageTreeMenuItem
                            objectName: "zincPageTreeMenuItem"
                            visible: !root.isMobile
                            height: root.isMobile ? 0 : implicitHeight
                            text: root.sidebarCollapsed ? qsTr("Show page tree") : qsTr("Hide page tree")
                            contentItem: Text {
                                text: root.menuShortcutLabel(parent.text, ShortcutPreferences.toggleSidebarShortcut)
                                font: parent.font
                                color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
                            }
                            onTriggered: {
                                root.sidebarCollapsed = !root.sidebarCollapsed
                                if (!root.sidebarCollapsed) sidebar.forceActiveFocus()
                            }
                        }
                    }
                    ExtensionsMenu {
                        id: zincExtensionsMenu
                        objectName: "zincExtensionsMenu"
                        onCommandTriggered: function(packageId, commandId) { root.runExtensionMenuCommand(packageId, commandId) }
                        onManageRequested: root.openExtensionsSettings()
                        onPanelRequested: function(packageId, panelId) {
                            if (ExtensionRegistry.isPanelOpen(packageId, panelId)) ExtensionRegistry.closePanel()
                            else ExtensionRegistry.openPanel(packageId, panelId)
                        }
                    }
                    MenuItem {
                        id: zincSettingsMenuItem
                        objectName: "zincSettingsMenuItem"
                        text: qsTr("Settings")
                        contentItem: Text {
                            text: root.menuShortcutLabel(parent.text, ShortcutPreferences.openSettingsShortcut)
                            font: parent.font
                            color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
                        }
                        onTriggered: settingsDialog.open()
                    }
                    Menu {
                        id: zincHelpMenu
                        objectName: "zincHelpMenu"
                        title: qsTr("Help")
                        implicitWidth: zincKeyboardShortcutsMenuItem.implicitWidth + leftPadding + rightPadding
                        MenuItem {
                            id: zincKeyboardShortcutsMenuItem
                            objectName: "zincKeyboardShortcutsMenuItem"
                            text: qsTr("Show keyboard shortcuts")
                            contentItem: Text {
                                text: root.menuShortcutLabel(parent.text, ShortcutPreferences.showShortcutHelpShortcut)
                                font: parent.font
                                color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
                            }
                            onTriggered: shortcutsDialog.open()
                        }
                        MenuItem {
                            objectName: "zincAboutMenuItem"
                            text: qsTr("About Zinc")
                            contentItem: Text {
                                text: parent.text
                                font: parent.font
                                color: ThemeManager.text
                            }
                            onTriggered: aboutDialog.open()
                        }
                    }
                }
            }

            DropArea {
                id: editorTabDropArea
                objectName: "editorTabBar"
                Layout.fillWidth: true
                Layout.preferredHeight: root.shouldShowEditorTabDropTarget ? editorTabFlow.implicitHeight + desktopHeader.verticalPadding * 2 : 0
                Layout.maximumHeight: Layout.preferredHeight
                clip: true
                visible: root.shouldShowEditorTabDropTarget
                keys: ["zinc-editor-tab"]

                Rectangle {
                    id: editorTabDragProxy
                    property string dragTabId: ""
                    property string dragTitle: ""
                    property string dragIcon: "📄"
                    parent: Overlay.overlay
                    width: 32
                    height: 32
                    radius: ThemeManager.radiusSmall
                    color: ThemeManager.surfaceActive
                    border.width: 1
                    border.color: ThemeManager.accent
                    opacity: 0
                    z: 1000000
                    Drag.active: root.draggingEditorTabId !== ""
                    Drag.keys: ["zinc-editor-tab"]
                    Drag.supportedActions: Qt.MoveAction
                    Drag.hotSpot.x: width / 2
                    Drag.hotSpot.y: height / 2
                    Drag.mimeData: { "text/plain": dragTabId }
                    Drag.onDragFinished: function(dropAction) {
                        root.debugUiLog("main tab drag finished", dragTitle || dragTabId, "action", dropAction)
                        if (root.draggingEditorTabId !== "" && !root.mainEditorTabDropHandled && dropAction === Qt.IgnoreAction) {
                            root.debugUiLog("main tab popped out", dragTitle || dragTabId)
                            root.popOutEditorTab(dragTabId)
                            root.resetMainEditorTabDrag()
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: ThemeManager.spacingSmall
                        anchors.rightMargin: ThemeManager.spacingSmall
                        spacing: ThemeManager.spacingSmall

                        Text {
                            text: editorTabDragProxy.dragIcon
                            color: ThemeManager.text
                            Layout.alignment: Qt.AlignVCenter
                        }

                        Text {
                            Layout.fillWidth: true
                            text: editorTabDragProxy.dragTitle
                            color: ThemeManager.text
                            elide: Text.ElideRight
                            font.pixelSize: ThemeManager.fontSizeSmall
                            Layout.alignment: Qt.AlignVCenter
                        }
                    }
                }

                onPositionChanged: function(drop) {
                    if (!drop.hasText) return
                }

                onDropped: function(drop) {
                    if (!drop.hasText) return
                    if (drop.text === root.draggingEditorTabId) return
                    root.debugUiLog("main tab dropped from Qt drop", editorTabDragProxy.dragTitle || drop.text)
                    if (root.popInEditorTabAtIndex(drop.text, root.editorTabInsertIndexAtX(editorTabFlow, editorTabFlow.mapFromItem(editorTabDropArea, drop.x, drop.y).x))) {
                        drop.accept(Qt.MoveAction)
                    }
                }

                ScrollableTabStrip {
                    id: desktopTabStrip
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    anchors.topMargin: desktopHeader.verticalPadding
                    anchors.bottomMargin: anchors.topMargin
                    tabRow: editorTabFlow
                    activeTabId: root.activeEditorTabId

                    Row {
                        id: editorTabFlow
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 0

                        Repeater {
                            model: root.editorTabs

                            delegate: Rectangle {
                                id: editorTabDelegate
                                objectName: "editorTabDelegate"
                                property string tabId: modelData.tabId
                                property bool draggingAfterThreshold: false
                                property real normalWidth: Math.min(220, desktopTabStrip.maximumTabWidth, tabRow.implicitWidth + ThemeManager.spacingSmall / 2)
                                opacity: modelData.tabId === root.draggingEditorTabId ? 0 : 1
                                width: modelData.tabId === root.draggingEditorTabId ? 0 : normalWidth
                                height: 32
                                radius: ThemeManager.radiusSmall
                                color: modelData.tabId === root.activeEditorTabId ? ThemeManager.surfaceActive : ThemeManager.background
                                border.width: 1
                                border.color: modelData.tabId === root.activeEditorTabId ? ThemeManager.accent : ThemeManager.border

                                MouseArea {
                                    id: tabMouse
                                    property real pressX: 0
                                    property real pressY: 0
                                    z: 10
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton
                                    drag.target: editorTabDragProxy
                                    drag.threshold: root.editorTabDragThresholdPx
                                    onPressed: function(mouse) {
                                        pressX = mouse.x
                                        pressY = mouse.y
                                        const mapped = tabMouse.mapToItem(editorTabDragProxy.parent, mouse.x, mouse.y)
                                        const global = tabMouse.mapToGlobal(mouse.x, mouse.y)
                                        editorTabDragProxy.x = mapped.x
                                        editorTabDragProxy.y = mapped.y
                                        editorTabDragProxy.width = editorTabDelegate.width
                                        editorTabDragProxy.height = editorTabDelegate.height
                                        editorTabDragProxy.dragTabId = modelData.tabId
                                        editorTabDragProxy.dragTitle = root.pageTitleLabel(modelData.pageId, modelData.title)
                                        editorTabDragProxy.dragIcon = modelData.icon || "📄"
                                        root.draggingEditorTabIcon = editorTabDragProxy.dragIcon
                                        editorTabDragWindow.x = global.x - editorTabDelegate.width / 2
                                        editorTabDragWindow.y = global.y - editorTabDelegate.height / 2
                                        editorTabDragWindow.width = editorTabDelegate.width
                                        editorTabDragWindow.height = editorTabDelegate.height
                                        editorTabDelegate.draggingAfterThreshold = false
                                    }
                                    onPositionChanged: function(mouse) {
                                        if (tabMouse.pressed && root.editorTabDragThresholdReached(tabMouse, mouse)
                                                && !editorTabDelegate.draggingAfterThreshold
                                                && root.beginMainEditorTabDrag(modelData.tabId, editorTabDragProxy.dragTitle)) {
                                            editorTabDelegate.draggingAfterThreshold = true
                                        }
                                        if (editorTabDelegate.draggingAfterThreshold) {
                                            const proxyPos = tabMouse.mapToItem(editorTabDragProxy.parent, mouse.x, mouse.y)
                                            const global = root.currentCursorGlobalPoint(tabMouse, mouse.x, mouse.y)
                                            editorTabDragProxy.x = proxyPos.x - editorTabDragProxy.width / 2
                                            editorTabDragProxy.y = proxyPos.y - editorTabDragProxy.height / 2
                                            editorTabDragWindow.x = global.x - editorTabDragWindow.width / 2
                                            editorTabDragWindow.y = global.y - editorTabDragWindow.height / 2
                                        }
                                    }
                                    onReleased: function(mouse) {
                                        const appRoot = root
                                        if (editorTabDelegate.draggingAfterThreshold) {
                                            const global = appRoot.currentCursorGlobalPoint(tabMouse, mouse.x, mouse.y)
                                            const insideTabBar = appRoot.globalPointInMainEditorTabBar(global.x, global.y)
                                            const local = appRoot.globalPointToMainEditorTabFlow(global.x, global.y)
                                            const insertIndex = appRoot.editorTabInsertIndexAtX(editorTabFlow, local.x)
                                            appRoot.debugUiLog("main tab release", editorTabDragProxy.dragTitle,
                                                "global", global.x, global.y,
                                                "insideMainTabBar", insideTabBar,
                                                "insertIndex", insertIndex)
                                            if (insideTabBar) {
                                                appRoot.finishMainEditorTabDrag(editorTabDragProxy.dragTabId,
                                                    editorTabDragProxy.dragTitle,
                                                    true,
                                                    insertIndex)
                                            } else {
                                                const targetWindowId = appRoot.poppedEditorWindowIdAtGlobalPoint(global.x, global.y)
                                                if (targetWindowId !== "") {
                                                    appRoot.moveEditorTabToPoppedWindowById(editorTabDragProxy.dragTabId, targetWindowId)
                                                    appRoot.resetMainEditorTabDrag()
                                                } else {
                                                    appRoot.finishMainEditorTabDrag(editorTabDragProxy.dragTabId,
                                                        editorTabDragProxy.dragTitle,
                                                        false,
                                                        insertIndex)
                                                }
                                            }
                                            editorTabDelegate.draggingAfterThreshold = false
                                            return
                                        }
                                        appRoot.resetMainEditorTabDrag()
                                        appRoot.activateEditorTab(modelData.tabId)
                                    }
                                    onCanceled: function() {
                                        editorTabDelegate.draggingAfterThreshold = false
                                        root.debugUiLog("main tab drag canceled", editorTabDragProxy.dragTitle)
                                        root.resetMainEditorTabDrag()
                                    }
                                }

                                RowLayout {
                                    id: tabRow
                                    z: 20
                                    anchors.fill: parent
                                    anchors.leftMargin: ThemeManager.spacingSmall / 2
                                    anchors.rightMargin: 0
                                    spacing: 0

                                    Text {
                                        Layout.fillWidth: true
                                        text: root.pageTitleLabel(modelData.pageId, modelData.title)
                                        color: ThemeManager.text
                                        elide: Text.ElideRight
                                        font.pixelSize: ThemeManager.fontSizeSmall
                                        Layout.alignment: Qt.AlignVCenter
                                    }

                                    ToolButton {
                                        objectName: "editorTabCloseButton"
                                        width: 22
                                        height: 22
                                        text: "×"
                                        contentItem: Text {
                                            text: parent.text
                                            color: ThemeManager.textSecondary
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        background: Rectangle {
                                            radius: ThemeManager.radiusSmall
                                            color: parent.hovered ? ThemeManager.surfaceHover : "transparent"
                                        }
                                        onClicked: root.closeEditorTab(modelData.tabId)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                visible: !root.shouldShowEditorTabDropTarget
            }

            Flow {
                id: editorHeaderActions
                Layout.preferredWidth: implicitWidth
                Layout.preferredHeight: implicitHeight
                Layout.alignment: Qt.AlignVCenter
                spacing: ThemeManager.spacingSmall

                ToolButton {
                    objectName: "desktopSettingsButton"
                    width: 32
                    height: 32
                    text: "⚙"
                    Accessible.name: qsTr("Settings")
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
                               : parent.hovered ? ThemeManager.surfaceHover : "transparent"
                    }
                    onClicked: settingsDialog.open()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Settings")
                }

                ToolButton {
                    id: viewHistoryBackButton
                    width: 32
                    height: 32
                    text: "←"
                    enabled: root.databaseActive && root.currentPage !== null && root.canNavigateBackInHistory()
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
                    onClicked: root.navigateBackInHistory()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Back")
                }

                ToolButton {
                    id: viewHistoryForwardButton
                    width: 32
                    height: 32
                    text: "→"
                    enabled: root.databaseActive && root.currentPage !== null && root.canNavigateForwardInHistory()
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
                    onClicked: root.navigateForwardInHistory()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Forward")
                }

                ToolButton {
                    id: editorModeToggleButton
                    height: 32
                    text: root.editorModeToggleLabel()
                    enabled: root.databaseActive && root.currentPage !== null
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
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
                    ToolTip.visible: hovered
                    ToolTip.text: root.editorMode === 1 ? qsTr("Hybrid") : qsTr("Markdown")
                }

                ToolButton {
                    id: desktopEditorMenuButton
                    width: 32
                    height: 32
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
                    ToolTip.text: qsTr("Editor options")

                    Menu {
                        id: desktopEditorOptionsMenu
                        objectName: "desktopEditorOptionsMenu"

                        TableDesignatorsMenu {
                            pageId: root.currentPage ? root.currentPage.id : ""
                        }

                        PageHistoryMenu {
                            pageId: root.currentPage ? root.currentPage.id : ""
                            historyVisible: desktopPageHistory.visible
                            onToggleRequested: {
                                const editor = root.editorMode === 0 ? root.blockEditor : root.markdownEditor
                                if (editor && editor.flushIfDirty) editor.flushIfDirty()
                                desktopPageHistory.visible ? desktopPageHistory.close() : desktopPageHistory.open()
                            }
                        }

                        MenuItem {
                            objectName: "desktopEditorFullWidthMenuItem"
                            text: qsTr("Full-width view")
                            checkable: true
                            enabled: root.canSetPageFullWidth(root.currentPage ? root.currentPage.id : "")
                            checked: root.pageFullWidth(root.currentPage ? root.currentPage.id : "")
                            onTriggered: root.togglePageFullWidth(root.currentPage ? root.currentPage.id : "")
                        }

                        MenuItem {
                            objectName: "desktopEditorOpenTabMenuItem"
                            text: qsTr("Open in new tab")
                            enabled: root.currentPage !== null
                            onTriggered: root.openCurrentPageInNewTab()
                        }

                        MenuItem {
                            objectName: "desktopEditorSharePageMenuItem"
                            text: qsTr("Share Page")
                            enabled: root.currentPage !== null
                            onTriggered: root.openShareDialog("page",
                                                              root.currentPage ? root.currentPage.id : "",
                                                              root.currentPage ? root.currentPage.title : "")
                        }

                        MenuItem {
                            objectName: "desktopEditorSharedWithMenuItem"
                            text: qsTr("Shared With…")
                            enabled: root.currentPage !== null
                            onTriggered: root.openSharedWithDialog(
                                             "page",
                                             root.currentPage ? root.currentPage.id : "",
                                             root.currentPage ? root.currentPage.title : "")
                        }

                        MenuItem {
                            objectName: "desktopEditorPopOutTabMenuItem"
                            text: qsTr("Pop tab out")
                            enabled: root.currentPage !== null
                            onTriggered: root.popOutActiveEditorTab()
                        }
                    }
                }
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

    ToolButton {
        id: sidebarPullTab
        objectName: "sidebarPullTab"
        anchors.left: parent.left
        anchors.top: desktopHeader.bottom
        anchors.topMargin: ThemeManager.spacingMedium
        width: 32
        height: 40
        z: 1
        visible: !root.isMobile && root.sidebarCollapsed
        text: "☰"
        Accessible.name: qsTr("Expand page tree")

        contentItem: Text {
            text: parent.text
            color: ThemeManager.text
            font.pixelSize: 20
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: ThemeManager.radiusMedium
            topLeftRadius: 0
            bottomLeftRadius: 0
            color: parent.pressed ? ThemeManager.surfaceActive
                   : parent.hovered ? ThemeManager.surfaceHover : ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
        }
        ToolTip.visible: hovered
        ToolTip.text: qsTr("Expand page tree (%1)").arg("Ctrl+\\") // i18n-ignore: shortcut
        onClicked: {
            root.sidebarCollapsed = false
            sidebar.forceActiveFocus()
        }
    }

    // Desktop layout using SplitView
    SplitView {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: desktopHeader.bottom
        anchors.bottom: parent.bottom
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
            visible: !sidebarCollapsed
            
            SplitView.preferredWidth: root.pageTreeSidebarWidth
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
                    
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("My Notes")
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
                        showSettings: false
                        onManualSyncRequested: root.requestManualSync()
                        onSettingsRequested: settingsDialog.open()
                    }

	                    ToolButton {
	                        objectName: "sidebarToggleButton"
	                        width: 24
	                        height: 24

	                        contentItem: Text {
	                            text: "⟨"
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
	                            ? qsTr("Expand sidebar (%1)").arg("Ctrl+\\") // i18n-ignore: shortcut
	                            : qsTr("Collapse sidebar (%1)").arg("Ctrl+\\") // i18n-ignore: shortcut

	                        Accessible.name: sidebarCollapsed ? qsTr("Expand sidebar") : qsTr("Collapse sidebar")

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
	                            ? qsTr("Expand actions")
	                            : qsTr("Collapse actions")

	                        Accessible.name: sidebarActionsCollapsed
	                            ? qsTr("Expand actions")
	                            : qsTr("Collapse actions")

	                        onClicked: sidebarActionsCollapsed = !sidebarActionsCollapsed
	                    }
                }
                
                DesktopSidebarActions {
                    Layout.fillWidth: true
                    Layout.preferredHeight: visible ? implicitHeight : 0
                    Layout.maximumHeight: Layout.preferredHeight
                    visible: !sidebarCollapsed && !sidebarActionsCollapsed
                    collapsed: sidebarActionsCollapsed
                    debugResizeLogging: root.debugSidebarResizeLogging
                    sortMode: pageTree.sortMode
                    canCreate: root.databaseActive

                    onNewPageRequested: pageTree.createPage("")
                    onFindRequested: searchDialog.open()
                    onGraphRequested: root.pageGraphVisible = !root.pageGraphVisible
                    onTodayRequested: root.openTodayPage()
                    onNewNotebookRequested: pageTree.beginNewNotebook()
                    onSortModeRequested: function(mode) { pageTree.sortMode = mode }
                }

                // Page tree
                WorkspaceFilesPane {
                    id: desktopFiles
                    syncController: appSyncController
                    objectName: "desktopWorkspaceFiles"
                    Layout.fillWidth: true
                    onOperationStarted: root.workspaceError = ""
                }
                PageTree {
                    id: pageTree
                    objectName: "pageTree"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    filesController: desktopFiles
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
                    
                    onCreatedPageSelected: function(pageId) {
                        scheduleLater(() => {
                            if (root.currentPage && root.currentPage.id === pageId) root.focusActiveEditor("title")
                        })
                    }

                    onPageSelected: function(pageId, title) {
                        root.navigateToPage(pageId, {
                            recordHistory: true,
                            syncSelection: false,
                            openMobileEditor: true
                        })
                    }

                    onOpenPageInNewTabRequested: function(pageId) {
                        root.openPageInNewTab(pageId)
                    }

                    onSharePageRequested: function(pageId, title) {
                        root.openShareDialog("page", pageId, title)
                    }

                    onShareNotebookRequested: function(notebookId, title) {
                        root.openShareDialog("notebook", notebookId, title)
                    }

                    onSharedWithPageRequested: function(pageId, title) {
                        root.openSharedWithDialog("page", pageId, title)
                    }

                    onSharedWithNotebookRequested: function(notebookId, title) {
                        root.openSharedWithDialog("notebook", notebookId, title)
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

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    ExtensionToolbar {
                        id: desktopExtensionToolbar
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                        onCommandRequested: function(packageId, commandId) { root.runExtensionFromChrome(packageId, commandId) }
                    }

                    StackLayout {
                        id: editorStack
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: root.pageGraphVisible ? 2 : (root.editorMode === 1 ? 1 : 0)

                        EditorTabCache {
                            id: desktopBlockEditorCache
                            workspaceChanging: root.workspaceChanging
                            startupWarmupEnabled: root.restoredEditorTabsReady
                            enabled: root.databaseActive
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            tabs: root.editorTabs
                            activeTabId: root.activeEditorTabId
                            currentPage: root.currentPage
                            editorComponent: Component {
                                BlockEditor {
                                    onExtensionSettingsRequested: root.openExtensionsSettings()
                                    filesController: root.activeFilesPane
                                    id: blockEditor
                                    property var tabPage: null
                                    cursorStates: root.editorCursorStates
                                    anchors.fill: parent
                                    topLeftReservedWidth: ThemeManager.spacingMedium
                                        + (sidebarPullTab.visible ? sidebarPullTab.width : 0)
                                    topRightReservedWidth: ThemeManager.spacingMedium
                                    enabled: root.databaseActive
                                    readOnly: tabPage ? !!tabPage.isReadOnly : false
                                    pageTitle: tabPage ? root.displayPageTitle(tabPage.id, tabPage.title) : ""
                                    pageIcon: (tabPage && tabPage.icon ? tabPage.icon : "📄")
                                    pageCreatedAt: tabPage ? (tabPage.createdAt || "") : ""
                                    pageUpdatedAt: tabPage ? (tabPage.updatedAt || "") : ""
                                    availablePages: pageTree.getAllPages()
                                    templatePagesProvider: () => pageTree.templatePages()
                                    realtimeSyncEnabled: root.bothAutoSyncEnabled
                                    peerSyncConnected: root.peerSyncConnected
                                    contentLoadingHint: root.startupSyncPending
                                    debugSyncUi: root.debugSyncUi
                                    debugSearchUi: root.debugSearchUi
                                    debugUi: root.debugUi
                                    debugKanban: developerConsoleController.debugKanban
                                    showRemoteCursor: root.bothAutoSyncEnabled
                                    remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                                    remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                                    remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                                    fullWidth: root.pageFullWidth(tabPage ? tabPage.id : "")

                                    onTitleEdited: function(newTitle) {
                                        if (tabPage) {
                                            tabPage.title = newTitle
                                            root.previewPageTitleInTrees(tabPage.id, newTitle)
                                            root.localTitlePreviewPageId = tabPage.id
                                            root.localTitlePreviewValue = newTitle
                                            if (root.debugSyncUi) {
                                                console.log("SYNCUI: titleEdited block pageId=", tabPage.id,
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
                                        root.openPageLink(targetPageId)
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
                                            root.navigateToPage(newId, { focusTarget: "content" })
                                        }
                                    }

                                    onCreateChildPageFromTemplateInlineRequested: function(templatePageId, blockIndex, replaceStart, replaceEnd) {
                                        root.createChildPageFromTemplateInline(blockEditor, templatePageId, blockIndex, replaceStart, replaceEnd)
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
                                            root.navigateToPage(newId, { focusTarget: "content" })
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
                            }
                        }

                    EditorTabCache {
                        id: desktopMarkdownEditorCache
                        workspaceChanging: root.workspaceChanging
                        startupWarmupEnabled: root.restoredEditorTabsReady
                        enabled: root.databaseActive
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        tabs: root.editorTabs
                        activeTabId: root.activeEditorTabId
                        currentPage: root.currentPage
                        editorComponent: Component {
                            MarkdownEditor {
                                onExtensionSettingsRequested: root.openExtensionsSettings()
                                onContentSaved: function(pageId) { root.scheduleOutgoingSnapshot() }
                                filesController: root.activeFilesPane
                                id: markdownEditor
                                property var tabPage: null
                                cursorStates: root.editorCursorStates
                                anchors.fill: parent
                                enabled: root.databaseActive
                                readOnly: tabPage ? !!tabPage.isReadOnly : false
                                pageTitle: tabPage ? root.displayPageTitle(tabPage.id, tabPage.title) : ""
                                pageIcon: (tabPage && tabPage.icon ? tabPage.icon : "📄")
                                pageCreatedAt: tabPage ? (tabPage.createdAt || "") : ""
                                pageUpdatedAt: tabPage ? (tabPage.updatedAt || "") : ""
                                availablePages: pageTree.getAllPages()
                                debugSearchUi: root.debugSearchUi
                                debugSyncUi: root.debugSyncUi
                                showRemoteCursor: root.bothAutoSyncEnabled
                                remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                                fullWidth: root.pageFullWidth(tabPage ? tabPage.id : "")

                                onTitleEdited: function(newTitle) {
                                    if (tabPage) {
                                        tabPage.title = newTitle
                                        root.previewPageTitleInTrees(tabPage.id, newTitle)
                                        root.localTitlePreviewPageId = tabPage.id
                                        root.localTitlePreviewValue = newTitle
                                        if (root.debugSyncUi) {
                                            console.log("SYNCUI: titleEdited markdown pageId=", tabPage.id,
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

                                onNavigateToPage: function(targetPageId) {
                                    root.openPageLink(targetPageId)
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
                    }

                    PageGraphView {
                        id: pageGraphView
                        objectName: "pageGraphView"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentPageId: currentPage ? currentPage.id : ""
                        onOpenPageRequested: function(pageId) {
                            if (!pageId || pageId === "") return
                            root.navigateToPage(pageId, {
                                recordHistory: true,
                                syncSelection: true,
                                openMobileEditor: false
                            })
                        }
                    }

                    ExtensionStatusBar {
                        id: desktopExtensionStatusBar
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                        onCommandRequested: function(packageId, commandId) { root.runExtensionFromChrome(packageId, commandId) }
                    }
                }
                }


            }

            DeveloperConsolePane {
                id: desktopDeveloperConsole
                Connections {
                    target: root
                    function onConsoleCommandFocusRequested() {
                        if (!root.isMobile && !root.developerConsolePoppedOut) desktopDeveloperConsole.focusCommandInput()
                    }
                }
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

        // Side pane of the extension panel the user opened from Zinc > Extensions.
        ExtensionPanel {
            id: desktopExtensionPanel
            SplitView.preferredWidth: 320
            SplitView.minimumWidth: 200
            SplitView.maximumWidth: 600
            onCommandRequested: function(packageId, commandId) { root.runExtensionFromChrome(packageId, commandId) }
            onCloseRequested: ExtensionRegistry.closePanel()
        }
    }

    Window {
        id: developerConsoleWindow
        title: qsTr("Zinc Developer Console")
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
            id: poppedOutDeveloperConsole
            Connections {
                target: root
                function onConsoleCommandFocusRequested() {
                    if (root.developerConsolePoppedOut) poppedOutDeveloperConsole.focusCommandInput()
                }
            }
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

    Window {
        id: editorTabDragWindow
        flags: Qt.ToolTip | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowTransparentForInput
        visible: root.draggingEditorTabId !== ""
        color: "transparent"

        Rectangle {
            anchors.fill: parent
            radius: ThemeManager.radiusSmall
            color: ThemeManager.surfaceActive
            border.width: 1
            border.color: ThemeManager.accent

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: ThemeManager.spacingSmall
                anchors.rightMargin: ThemeManager.spacingSmall
                spacing: ThemeManager.spacingSmall

                Text {
                    text: root.draggingEditorTabIcon
                    color: ThemeManager.text
                    Layout.alignment: Qt.AlignVCenter
                }

                Text {
                    Layout.fillWidth: true
                    text: root.draggingEditorTabTitle
                    color: ThemeManager.text
                    elide: Text.ElideRight
                    font.pixelSize: ThemeManager.fontSizeSmall
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }
    }

    ListModel { id: poppedEditorWindowModel }

    Instantiator {
        id: poppedEditorWindowRepeater
        objectName: "poppedEditorWindowRepeater"
        model: poppedEditorWindowModel

        delegate: Window {
            id: poppedEditorWindow
            required property string windowId
            PageHistoryView {
                id: poppedPageHistory
                pageId: poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.pageId : ""
            }

            readonly property var editorCaches: [poppedBlockEditorCache, poppedMarkdownEditorCache]
            readonly property var poppedBlockEditor: poppedBlockEditorCache.activeEditor
            readonly property var poppedMarkdownEditor: poppedMarkdownEditorCache.activeEditor
            property var windowModel: {
                root.poppedEditorRevision
                return root.poppedEditorWindowById(windowId)
            }
            property var activeTab: {
                root.poppedEditorRevision
                return root.activePoppedEditorTab(windowModel)
            }
            x: 0
            y: 0
            width: 900
            height: 640
            minimumWidth: 420
            minimumHeight: 360
            visible: true
            color: ThemeManager.background
            title: activeTab ? qsTr("%1 - Zinc").arg(root.pageTitleLabel(activeTab.pageId, activeTab.title)) : "Zinc" // i18n-ignore: product name

            onClosing: function(close) {
                if (windowModel) {
                    close.accepted = root.closePoppedEditorWindow(windowModel.windowId)
                }
            }

            function rememberGeometry() {
                if (!windowModel) return
                root.rememberPoppedEditorWindowGeometry(windowModel.windowId, x, y, width, height)
            }

            function rememberGlobalBounds() {
                if (!windowModel || !poppedEditorWindowDropArea) return
                const topLeft = poppedEditorWindowDropArea.mapToGlobal(0, 0)
                root.rememberPoppedEditorWindowGlobalBounds(windowModel.windowId,
                    topLeft.x,
                    topLeft.y,
                    poppedEditorWindowDropArea.width,
                    poppedEditorWindowDropArea.height)
                root.debugUiLog("secondary window bounds", windowModel.windowId,
                    "window", x, y, width, height,
                    "global", topLeft.x, topLeft.y, poppedEditorWindowDropArea.width, poppedEditorWindowDropArea.height)
            }

            function rememberWindowState() {
                rememberGeometry()
                root.scheduleLater(rememberGlobalBounds)
            }

            Component.onCompleted: {
                const geometry = root.poppedEditorWindowGeometryFor(windowModel ? windowModel.windowId : "")
                if (geometry.x !== undefined) x = geometry.x
                if (geometry.y !== undefined) y = geometry.y
                width = geometry.width || 900
                height = geometry.height || 640
                if (windowModel) root.rememberPoppedEditorWindowObject(windowModel.windowId, poppedEditorWindow)
                rememberWindowState()
            }
            Component.onDestruction: root.rememberPoppedEditorWindowObject(windowId, null)
            onXChanged: rememberWindowState()
            onYChanged: rememberWindowState()
            onWidthChanged: rememberWindowState()
            onHeightChanged: rememberWindowState()

            onActiveChanged: {
                root.poppedEditorWindowActive = active
                if (active && windowModel) {
                    root.activeSecondaryEditorWindowId = windowModel.windowId
                    root.debugUiLog("active editor window", "secondary", root.tabLogTitle(activeTab))
                }
            }

            function focusEditorContent() {
                const editor = root.editorMode === 1 ? poppedMarkdownEditor : poppedBlockEditor
                editor.focusContent()
            }

            onActiveTabChanged: poppedPageLoadTimer.restart()

            Timer {
                id: poppedPageLoadTimer
                interval: 0
                onTriggered: {
                    if (root.workspaceChanging || !poppedEditorWindow.activeTab) return
                    const tab = poppedEditorWindow.activeTab
                    root.debugUiLog("secondary active tab", root.tabLogTitle(tab))
                    if (root.editorMode === 0) poppedBlockEditorCache.loadPage(tab.pageId)
                    if (root.editorMode === 1) poppedMarkdownEditorCache.loadPage(tab.pageId)
                }
            }

            function switchPoppedEditorMode() {
                if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
                const pageId = activeTab && activeTab.pageId ? activeTab.pageId : ""
                if (root.editorMode === 0) {
                    root.persistEditorMode(1)
                    if (pageId && poppedMarkdownEditorCache) poppedMarkdownEditorCache.loadPage(pageId)
                    return true
                }
                root.persistEditorMode(0)
                if (pageId && poppedBlockEditorCache) poppedBlockEditorCache.loadPage(pageId)
                return true
            }

            DropArea {
                id: poppedEditorWindowDropArea
                objectName: "poppedEditorWindowDropArea"
                anchors.fill: parent
                keys: ["zinc-editor-tab"]

                onDropped: function(drop) {
                    if (!drop.hasText) return
                    const target = poppedEditorWindow.activeTab
                    if (!target) return
                    if (root.moveEditorTabToPoppedWindow(drop.text, target.tabId)) {
                        drop.accept(Qt.MoveAction)
                        root.mainEditorTabDropHandled = true
                        root.debugUiLog("tab dropped into secondary window", root.tabLogTitle(target))
                        root.resetMainEditorTabDrag()
                    }
                }

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    Rectangle {
                        id: poppedTabHeader
                        Layout.fillWidth: true
                        readonly property int verticalPadding: Math.max(1, Math.round(ThemeManager.spacingTiny / 2))
                        Layout.preferredHeight: poppedHeaderRow.implicitHeight + verticalPadding * 2
                        color: ThemeManager.surface
                        border.width: 1
                        border.color: ThemeManager.border

                        RowLayout {
                            id: poppedHeaderRow
                            anchors.fill: parent
                            anchors.margins: ThemeManager.spacingSmall
                            anchors.topMargin: poppedTabHeader.verticalPadding
                            anchors.bottomMargin: poppedTabHeader.verticalPadding
                            spacing: ThemeManager.spacingSmall

                            ScrollableTabStrip {
                                id: poppedTabStrip
                                Layout.fillWidth: true
                                Layout.preferredHeight: 32
                                tabRow: poppedTabRow
                                activeTabId: poppedEditorWindow.windowModel ? poppedEditorWindow.windowModel.activeTabId : ""

                                Row {
                                    id: poppedTabRow
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 0

                                    Repeater {
                                        model: {
                                            root.poppedEditorRevision
                                            return poppedEditorWindow.windowModel ? poppedEditorWindow.windowModel.tabs : []
                                        }

                                        delegate: Rectangle {
                                            id: poppedTabButton
                                            objectName: "poppedEditorTabButton"
                                            property string tabId: modelData.tabId
                                            property bool draggingAfterThreshold: false
                                            width: Math.min(220, poppedTabStrip.maximumTabWidth, poppedTabButtonRow.implicitWidth + ThemeManager.spacingSmall / 2)
                                            height: 32
                                            radius: ThemeManager.radiusSmall
                                            color: modelData.tabId === poppedEditorWindow.windowModel.activeTabId ? ThemeManager.surfaceActive : ThemeManager.background
                                            border.width: 1
                                            border.color: modelData.tabId === poppedEditorWindow.windowModel.activeTabId ? ThemeManager.accent : ThemeManager.border

                                            Drag.active: draggingAfterThreshold && poppedTabMouse.drag.active
                                            Drag.keys: ["zinc-editor-tab"]
                                            Drag.supportedActions: Qt.MoveAction
                                            Drag.hotSpot.x: width / 2
                                            Drag.hotSpot.y: height / 2
                                            Drag.mimeData: { "text/plain": modelData.tabId }

                                            MouseArea {
                                                id: poppedTabMouse
                                                property real pressX: 0
                                                property real pressY: 0
                                                anchors.fill: parent
                                                acceptedButtons: Qt.LeftButton
                                                drag.target: poppedTabButton
                                                drag.threshold: root.editorTabDragThresholdPx
                                                onPressed: function(mouse) {
                                                    pressX = mouse.x
                                                    pressY = mouse.y
                                                    root.draggingEditorTabTitle = root.pageTitleLabel(modelData.pageId, modelData.title)
                                                    root.draggingEditorTabIcon = modelData.icon || "📄"
                                                    poppedTabButton.draggingAfterThreshold = false
                                                }
                                                onPositionChanged: function(mouse) {
                                                    if (poppedTabMouse.pressed && root.editorTabDragThresholdReached(poppedTabMouse, mouse)
                                                            && !poppedTabButton.draggingAfterThreshold) {
                                                        poppedTabButton.draggingAfterThreshold = true
                                                        const global = root.currentCursorGlobalPoint(poppedTabMouse, mouse.x, mouse.y)
                                                        editorTabDragWindow.width = poppedTabButton.width
                                                        editorTabDragWindow.height = poppedTabButton.height
                                                        editorTabDragWindow.x = global.x - editorTabDragWindow.width / 2
                                                        editorTabDragWindow.y = global.y - editorTabDragWindow.height / 2
                                                        root.beginMainEditorTabDrag(modelData.tabId, root.draggingEditorTabTitle)
                                                        root.debugUiLog("secondary tab picked up", root.draggingEditorTabTitle)
                                                    }
                                                    if (poppedTabButton.draggingAfterThreshold) {
                                                        const global = root.currentCursorGlobalPoint(poppedTabMouse, mouse.x, mouse.y)
                                                        editorTabDragWindow.x = global.x - editorTabDragWindow.width / 2
                                                        editorTabDragWindow.y = global.y - editorTabDragWindow.height / 2
                                                    }
                                                }
                                                onReleased: function(mouse) {
                                                    const appRoot = root
                                                    if (poppedTabButton.draggingAfterThreshold) {
                                                        const global = appRoot.currentCursorGlobalPoint(poppedTabMouse, mouse.x, mouse.y)
                                                        const insideMainTabBar = appRoot.globalPointInMainEditorTabBar(global.x, global.y)
                                                        const insideMainWindow = appRoot.cursorIsInsideMainWindow()
                                                        const local = appRoot.globalPointToMainEditorTabFlow(global.x, global.y)
                                                        const insertIndex = insideMainTabBar
                                                            ? appRoot.editorTabInsertIndexAtX(editorTabFlow, local.x)
                                                            : (appRoot.editorTabs || []).length
                                                        appRoot.debugUiLog("secondary tab release", appRoot.draggingEditorTabTitle,
                                                            "global", global.x, global.y,
                                                            "insideMainTabBar", insideMainTabBar,
                                                            "insideMainWindow", insideMainWindow,
                                                            "insertIndex", insertIndex)
                                                        if (insideMainWindow) {
                                                            appRoot.popInEditorTabAtIndex(modelData.tabId, insertIndex)
                                                        } else {
                                                            const targetWindowId = appRoot.poppedEditorWindowIdAtGlobalPoint(global.x, global.y)
                                                            if (targetWindowId !== "" && targetWindowId !== poppedEditorWindow.windowModel.windowId) {
                                                                appRoot.moveEditorTabToPoppedWindowById(modelData.tabId, targetWindowId)
                                                            } else {
                                                                appRoot.debugUiLog("secondary tab returned to main fallback", appRoot.draggingEditorTabTitle)
                                                                appRoot.popInEditorTabAtIndex(modelData.tabId, insertIndex)
                                                            }
                                                        }
                                                        poppedTabButton.draggingAfterThreshold = false
                                                        poppedTabButton.x = 0
                                                        poppedTabButton.y = 0
                                                        appRoot.resetMainEditorTabDrag()
                                                        return
                                                    }
                                                    appRoot.resetMainEditorTabDrag()
                                                    appRoot.activatePoppedEditorTab(poppedEditorWindow.windowModel.windowId, modelData.tabId)
                                                }
                                            }

                                            RowLayout {
                                                id: poppedTabButtonRow
                                                anchors.fill: parent
                                                anchors.leftMargin: ThemeManager.spacingSmall / 2
                                                anchors.rightMargin: 0
                                                spacing: 0

                                                Text {
                                                    Layout.fillWidth: true
                                                    text: root.pageTitleLabel(modelData.pageId, modelData.title)
                                                    color: ThemeManager.text
                                                    elide: Text.ElideRight
                                                    font.pixelSize: ThemeManager.fontSizeSmall
                                                    Layout.alignment: Qt.AlignVCenter
                                                }

                                                ToolButton {
                                                    enabled: root.draggingEditorTabId === ""
                                                    z: 11
                                                    width: 24
                                                    height: 24
                                                    text: "×"
                                                    onClicked: root.closePoppedEditorTab(modelData.tabId)
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            ToolButton {
                                objectName: "poppedEditorModeToggleButton"
                                text: root.editorModeToggleLabel()
                                enabled: root.databaseActive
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
                                onClicked: poppedEditorWindow.switchPoppedEditorMode()
                                ToolTip.visible: hovered
                                ToolTip.text: root.editorMode === 1 ? qsTr("Hybrid") : qsTr("Markdown")
                            }

                            ToolButton {
                                objectName: "poppedEditorMenuButton"
                                text: "⋯"
                                enabled: root.databaseActive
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
                                onClicked: poppedEditorOptionsMenu.popup()

                                Menu {
                                    id: poppedEditorOptionsMenu
                                    objectName: "poppedEditorOptionsMenu"

                                    PageHistoryMenu {
                                        pageId: poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.pageId : ""
                                        historyVisible: poppedPageHistory.visible
                                        onToggleRequested: {
                                            const editor = root.editorMode === 0 ? poppedEditorWindow.poppedBlockEditor : poppedEditorWindow.poppedMarkdownEditor
                                            if (editor && editor.flushIfDirty) editor.flushIfDirty()
                                            poppedPageHistory.visible ? poppedPageHistory.close() : poppedPageHistory.open()
                                        }
                                    }

                                    MenuItem {
                                        objectName: "poppedEditorFullWidthMenuItem"
                                        text: qsTr("Full-width view")
                                        checkable: true
                                        enabled: root.canSetPageFullWidth(poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.pageId : "")
                                        checked: root.pageFullWidth(poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.pageId : "")
                                        onTriggered: root.togglePageFullWidth(poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.pageId : "")
                                    }

                                    MenuItem {
                                        objectName: "poppedEditorOpenTabMenuItem"
                                        text: qsTr("Open in new tab")
                                        enabled: poppedEditorWindow.activeTab && poppedEditorWindow.activeTab.pageId !== ""
                                        onTriggered: root.openPoppedPageInNewTab(poppedEditorWindow.activeTab.pageId, poppedEditorWindow.windowModel.windowId)
                                    }

                                    MenuItem {
                                        objectName: "poppedEditorSharePageMenuItem"
                                        text: qsTr("Share Page")
                                        enabled: poppedEditorWindow.activeTab && poppedEditorWindow.activeTab.pageId !== ""
                                        onTriggered: root.openShareDialog("page",
                                                                          poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.pageId : "",
                                                                          poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.title : "")
                                    }

                                    MenuItem {
                                        objectName: "poppedEditorSharedWithMenuItem"
                                        text: qsTr("Shared With…")
                                        enabled: poppedEditorWindow.activeTab &&
                                                 poppedEditorWindow.activeTab.pageId !== ""
                                        onTriggered: root.openSharedWithDialog(
                                                         "page",
                                                         poppedEditorWindow.activeTab
                                                             ? poppedEditorWindow.activeTab.pageId : "",
                                                         poppedEditorWindow.activeTab
                                                             ? poppedEditorWindow.activeTab.title : "")
                                    }

                                    MenuItem {
                                        objectName: "poppedEditorPopInMenuItem"
                                        text: qsTr("Pop tab in")
                                        enabled: !!poppedEditorWindow.activeTab
                                        onTriggered: root.popInEditorTab(poppedEditorWindow.activeTab.tabId)
                                    }

                                    MenuItem {
                                        objectName: "poppedEditorCloseWindowMenuItem"
                                        text: qsTr("Close editor window")
                                        enabled: !!poppedEditorWindow.windowModel
                                        onTriggered: root.closePoppedEditorWindow(poppedEditorWindow.windowModel.windowId)
                                    }
                                }
                            }
                        }
                    }

                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: root.editorMode === 1 ? 1 : 0

                        EditorTabCache {
                            id: poppedBlockEditorCache
                            workspaceChanging: root.workspaceChanging
                            startupWarmupEnabled: root.restoredEditorTabsReady
                            enabled: root.databaseActive
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            tabs: poppedEditorWindow.windowModel ? poppedEditorWindow.windowModel.tabs : []
                            activeTabId: poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.tabId : ""
                            currentPage: poppedEditorWindow.activeTab ? root.currentPageFromPage(root.pageById(poppedEditorWindow.activeTab.pageId), poppedEditorWindow.activeTab.pageId) : null
                            editorComponent: Component {
                                BlockEditor {
                                    onExtensionSettingsRequested: root.openExtensionsSettings()
                                    filesController: root.activeFilesPane
                                    id: poppedBlockEditor
                                    property var tabPage: null
                                    cursorStates: root.editorCursorStates
                                    anchors.fill: parent
                                    enabled: root.databaseActive
                                    readOnly: tabPage && DataStore.getPage
                                        ? !!DataStore.getPage(tabPage.id).isReadOnly : false
                                    pageTitle: tabPage ? root.displayPageTitle(tabPage.id, tabPage.title) : ""
                                    pageIcon: tabPage ? (tabPage.icon || "📄") : "📄"
                                    pageCreatedAt: tabPage ? (tabPage.createdAt || "") : ""
                                    pageUpdatedAt: tabPage ? (tabPage.updatedAt || "") : ""
                                    availablePages: pageTree.getAllPages()
                                    realtimeSyncEnabled: root.bothAutoSyncEnabled
                                    peerSyncConnected: root.peerSyncConnected
                                    contentLoadingHint: root.startupSyncPending
                                    debugSyncUi: root.debugSyncUi
                                    debugSearchUi: root.debugSearchUi
                                    debugUi: root.debugUi
                                    debugKanban: developerConsoleController.debugKanban
                                    showRemoteCursor: root.bothAutoSyncEnabled
                                    remoteCursorPageId: appSyncController ? appSyncController.remoteCursorPageId : ""
                                    remoteCursorBlockIndex: appSyncController ? appSyncController.remoteCursorBlockIndex : -1
                                    remoteCursorPos: appSyncController ? appSyncController.remoteCursorPos : -1
                                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                                    fullWidth: root.pageFullWidth(tabPage ? tabPage.id : "")

                                    onTitleEdited: function(newTitle) {
                                        if (tabPage) root.previewPageTitleInTrees(tabPage.id, newTitle)
                                    }

                                    onTitleEditingFinished: function(pageId, newTitle) {
                                        root.commitPageTitleInTrees(pageId, newTitle)
                                    }

                                    onPageIconSelected: function(pageId, icon) {
                                        root.setCurrentPageIcon(pageId, icon)
                                    }

                                    onContentSaved: function(pageId) {
                                        root.scheduleOutgoingSnapshot()
                                    }
                                }
                            }
                        }

                        EditorTabCache {
                            id: poppedMarkdownEditorCache
                            workspaceChanging: root.workspaceChanging
                            startupWarmupEnabled: root.restoredEditorTabsReady
                            enabled: root.databaseActive
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            tabs: poppedEditorWindow.windowModel ? poppedEditorWindow.windowModel.tabs : []
                            activeTabId: poppedEditorWindow.activeTab ? poppedEditorWindow.activeTab.tabId : ""
                            currentPage: poppedEditorWindow.activeTab ? root.currentPageFromPage(root.pageById(poppedEditorWindow.activeTab.pageId), poppedEditorWindow.activeTab.pageId) : null
                            editorComponent: Component {
                                MarkdownEditor {
                                    onExtensionSettingsRequested: root.openExtensionsSettings()
                                    onContentSaved: function(pageId) { root.scheduleOutgoingSnapshot() }
                                    filesController: root.activeFilesPane
                                    id: poppedMarkdownEditor
                                    property var tabPage: null
                                    cursorStates: root.editorCursorStates
                                    anchors.fill: parent
                                    enabled: root.databaseActive
                                    readOnly: tabPage && DataStore.getPage
                                        ? !!DataStore.getPage(tabPage.id).isReadOnly : false
                                    pageTitle: tabPage ? root.displayPageTitle(tabPage.id, tabPage.title) : ""
                                    pageIcon: tabPage ? (tabPage.icon || "📄") : "📄"
                                    pageCreatedAt: tabPage ? (tabPage.createdAt || "") : ""
                                    pageUpdatedAt: tabPage ? (tabPage.updatedAt || "") : ""
                                    availablePages: pageTree.getAllPages()
                                    debugSearchUi: root.debugSearchUi
                                    debugSyncUi: root.debugSyncUi
                                    showRemoteCursor: root.bothAutoSyncEnabled
                                    remoteCursors: appSyncController ? appSyncController.remoteCursors : []
                                    fullWidth: root.pageFullWidth(tabPage ? tabPage.id : "")

                                    onTitleEdited: function(newTitle) {
                                        if (tabPage) root.previewPageTitleInTrees(tabPage.id, newTitle)
                                    }

                                    onTitleEditingFinished: function(pageId, newTitle) {
                                        root.commitPageTitleInTrees(pageId, newTitle)
                                    }

                                    onPageIconSelected: function(pageId, icon) {
                                        root.setCurrentPageIcon(pageId, icon)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Shortcut {
                context: Qt.WindowShortcut
                sequence: ShortcutPreferences.openCurrentPageInNewTabShortcut
                onActivated: {
                    if (poppedEditorWindow.windowModel) {
                        root.activeSecondaryEditorWindowId = poppedEditorWindow.windowModel.windowId
                    }
                    if (poppedEditorWindow.activeTab) {
                        root.openPoppedPageInNewTab(poppedEditorWindow.activeTab.pageId, poppedEditorWindow.windowModel.windowId)
                    }
                }
            }

            Shortcut {
                context: Qt.WindowShortcut
                sequence: ShortcutPreferences.closeEditorTabShortcut
                onActivated: {
                    if (poppedEditorWindow.activeTab) root.closePoppedEditorTab(poppedEditorWindow.activeTab.tabId)
                }
            }

            Shortcut {
                context: Qt.WindowShortcut
                sequence: ShortcutPreferences.previousEditorTabShortcut
                onActivated: {
                    if (poppedEditorWindow.windowModel && root.cyclePoppedEditorTabs(poppedEditorWindow.windowModel.windowId, -1)) {
                        scheduleLater(() => { if (poppedEditorWindow) poppedEditorWindow.focusEditorContent() })
                    }
                }
            }

            Shortcut {
                context: Qt.WindowShortcut
                sequence: ShortcutPreferences.nextEditorTabShortcut
                onActivated: {
                    if (poppedEditorWindow.windowModel && root.cyclePoppedEditorTabs(poppedEditorWindow.windowModel.windowId, 1)) {
                        scheduleLater(() => { if (poppedEditorWindow) poppedEditorWindow.focusEditorContent() })
                    }
                }
            }
        }
    }
    
    // Dialogs
    SearchDialog {
        id: searchDialog
        debugSearchUi: root.debugSearchUi
        
        onResultSelected: function(pageId, blockId, blockIndex) {
            const page = DataStore ? DataStore.getPage(pageId) : null
            const title = page && page.title ? page.title : Placeholders.untitledPage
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
                if (mobileStack && mobileStack.depth === 1) mobileStack.push(mobileEditorComponent)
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
        objectName: "pairingDialog"
        externalSyncController: appSyncController
    }

    SharedUserPairingDialog {
        id: sharedUserPairingDialog
        parent: Overlay.overlay
        syncController: appSyncController

        onUserPaired: function(contactId) {
            if (!root.pendingShareTarget) return
            root.grantShareTarget(root.pendingShareTarget, contactId)
            root.pendingShareTarget = null
        }
    }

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

    function hasPendingConflict(pageId) {
        const activePageId = syncConflictDialog.visible ? syncConflictDialog.pageId : ""
        return ConflictQueue.isPending(activePageId, pendingSyncConflicts, pageId)
    }

    function fullSyncConflict(conflict) {
        if (!DataStore || !DataStore.getPageConflict) return conflict
        const fullConflict = DataStore.getPageConflict(conflict.pageId)
        return fullConflict && fullConflict.pageId ? fullConflict : conflict
    }

    function enqueueOutstandingConflicts() {
        if (!root.hostsAppServices) return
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
        // DataStore emits pageConflictsChanged then pageConflictDetected for the same page.
        if (hasPendingConflict(conflict.pageId)) return
        const resolvedConflict = root.fullSyncConflict(conflict)
        if (root.debugSyncUi) console.log("SYNCUI: showSyncConflict pageId=", conflict.pageId, "dialogVisible=", syncConflictDialog.visible)
        if (syncConflictDialog.visible) {
            pendingSyncConflicts.push(resolvedConflict)
            return
        }
        syncConflictDialog.conflict = resolvedConflict
        syncConflictDialog.open()
    }

    function openShareDialog(kind, targetId, title) {
        if (!targetId || targetId === "") return
        shareTargetDialog.openForTarget(kind, targetId, title || "")
    }

    function openSharedWithDialog(kind, targetId, title) {
        if (!targetId || targetId === "") return
        sharedWithDialog.openForTarget(kind, targetId, title || "")
    }

    function grantShareTarget(target, contactId) {
        if (!target || !target.id || !contactId) return
        if (target.kind === "notebook") {
            DataStore.setNotebookShareAccess(target.id, contactId, target.accessMode)
            return
        }
        DataStore.setPageShareAccess(target.id, contactId, target.accessMode, !!target.includeChildPages)
    }

    // Exchanges shared pages with every shared contact (C++; zincd runs the same service).
    // Only the window hosting app services runs it, so one process sends each payload once.
    ShareContactService {
        objectName: "shareContactService"
        syncController: root.appSyncController
        enabled: root.hostsAppServices
        debugLogging: root.debugSyncUi
    }

    readonly property bool bothAutoSyncEnabled: SyncPreferences.autoSyncEnabled &&
                                               appSyncController &&
                                               appSyncController.remoteAutoSyncEnabled
    readonly property bool peerSyncConnected: SyncPreferences.autoSyncEnabled &&
                                             !!appSyncController &&
                                             appSyncController.peerCount > 0

    SyncConflictDialog {
        id: syncConflictDialog
        parent: Overlay.overlay

        onClosed: {
            const queued = ConflictQueue.nextOutstanding(
                pendingSyncConflicts,
                pageId => !DataStore || !DataStore.hasPageConflict || DataStore.hasPageConflict(pageId))
            pendingSyncConflicts = queued.remaining
            if (queued.next) {
                syncConflictDialog.conflict = root.fullSyncConflict(queued.next)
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

    ThemedDialog {
        id: shareTargetDialog
        parent: Overlay.overlay
        modal: true
        title: targetKind === "notebook" ? qsTr("Share Notebook") : qsTr("Share Page")
        standardButtons: Dialog.NoButton
        width: Math.min(460, root.width * 0.9)

        property string targetKind: "page"
        property string targetId: ""
        property string targetTitle: ""
        property string statusText: ""
        property string accessMode: "view"
        property bool includeChildPages: false
        property bool targetHasChildPages: false

        function refreshSharedUsers() {
            sharedUsersModel.clear()
            const users = DataStore && DataStore.getSharedUsers ? DataStore.getSharedUsers() : []
            for (let i = 0; i < users.length; i++) {
                sharedUsersModel.append(users[i])
            }
        }

        function openForTarget(kind, targetId, title) {
            targetKind = kind === "notebook" ? "notebook" : "page"
            shareTargetDialog.targetId = targetId || ""
            targetTitle = title || ""
            statusText = ""
            accessMode = "view"
            includeChildPages = false
            targetHasChildPages = targetKind === "page" && !!DataStore && !!DataStore.getAllPages &&
                (DataStore.getAllPages() || []).some(page => page && page.parentId === shareTargetDialog.targetId)
            refreshSharedUsers()
            open()
        }

        function grantAccess(user) {
            if (!user || !user.contactId) return
            root.grantShareTarget(shareTarget(), user.contactId)
            const mode = root.shareAccessModeLabel(accessMode)
            //: %1 is the user's name, %2 the access mode ("view" or "edit")
            shareTargetDialog.statusText = targetKind === "notebook" ? qsTr("Notebook shared with %1 (%2)").arg(user.displayName).arg(mode)
                : includeChildPages && targetHasChildPages ? qsTr("Page and child pages shared with %1 (%2)").arg(user.displayName).arg(mode)
                : qsTr("Page shared with %1 (%2)").arg(user.displayName).arg(mode)
        }

        function shareTarget() {
            return {
                kind: targetKind,
                id: targetId,
                accessMode: accessMode,
                includeChildPages: includeChildPages
            }
        }

        function pairToShare() {
            root.pendingShareTarget = shareTarget()
            close()
            sharedUserPairingDialog.open()
        }

        ListModel {
            id: sharedUsersModel
        }

        Connections {
            target: DataStore
            function onSharedUsersChanged() {
                if (shareTargetDialog.visible) shareTargetDialog.refreshSharedUsers()
            }
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: shareTargetDialog.targetTitle !== "" ? shareTargetDialog.targetTitle : shareTargetDialog.title
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            SettingsComboBox {
                Layout.fillWidth: true
                model: [
                    { value: "view", text: root.shareAccessModeLabel("view") }, // i18n-ignore: stored value
                    { value: "edit", text: root.shareAccessModeLabel("edit") } // i18n-ignore: stored value
                ]
                textRole: "text"
                valueRole: "value"
                currentIndex: shareTargetDialog.accessMode === "edit" ? 1 : 0
                onActivated: shareTargetDialog.accessMode = currentValue
            }

            SettingsCheckBox {
                objectName: "shareIncludeChildPagesCheckBox"
                Layout.fillWidth: true
                visible: shareTargetDialog.targetHasChildPages
                text: qsTr("Include child pages")
                checked: shareTargetDialog.includeChildPages
                onToggled: shareTargetDialog.includeChildPages = checked
            }

            Text {
                Layout.fillWidth: true
                text: sharedUsersModel.count > 0
                      ? qsTr("Choose a contact to share with. Only this item is shared — not your full workspace.")
                      : qsTr("No share contacts yet. Add a contact to share specific pages or notebooks.")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Repeater {
                model: sharedUsersModel

                Button {
                    Layout.fillWidth: true
                    text: model.deviceName && model.deviceName !== "" &&
                          model.deviceName.toLowerCase() !== model.displayName.toLowerCase()
                          ? model.displayName + " (" + model.deviceName + ")"
                          : model.displayName
                    enabled: model.contactId !== "" && model.shareChannelId !== ""
                    onClicked: {
                        shareTargetDialog.grantAccess(model)
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                text: shareTargetDialog.statusText
                visible: shareTargetDialog.statusText !== ""
                color: ThemeManager.success
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Button {
                    text: qsTr("Add Contact…")
                    onClicked: shareTargetDialog.pairToShare()
                }

                Button {
                    text: qsTr("Close")
                    onClicked: shareTargetDialog.close()
                }
            }
        }
    }

    Popup {
        id: pageLinkNotice
        objectName: "pageLinkNotice"
        parent: Overlay.overlay
        x: Math.round((parent.width - width) / 2)
        y: parent.height - height - ThemeManager.spacingXXLarge
        width: Math.min(noticeText.implicitWidth + leftPadding + rightPadding, parent.width - 2 * ThemeManager.spacingLarge)
        padding: ThemeManager.spacingMedium
        modal: false
        focus: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        property string message: ""

        function show(text) {
            message = text
            open()
            hideTimer.restart()
        }

        Timer {
            id: hideTimer
            interval: 3500
            onTriggered: pageLinkNotice.close()
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.warning
            radius: ThemeManager.radiusLarge
        }

        contentItem: Text {
            id: noticeText
            text: pageLinkNotice.message
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
        }
    }

    ThemedDialog {
        id: sharedWithDialog
        parent: Overlay.overlay
        modal: true
        title: qsTr("Shared With")
        standardButtons: Dialog.NoButton
        width: Math.min(460, root.width * 0.9)

        property string targetKind: "page"
        property string targetId: ""
        property string targetTitle: ""
        property string statusText: ""

        function refreshGrants() {
            grantsModel.clear()
            if (!DataStore || targetId === "") return
            const grants = targetKind === "notebook"
                ? DataStore.getNotebookShareGrants(targetId)
                : DataStore.getPageShareGrants(targetId)
            for (let i = 0; i < grants.length; i++) grantsModel.append(grants[i])
        }

        function openForTarget(kind, itemId, itemTitle) {
            targetKind = kind === "notebook" ? "notebook" : "page"
            targetId = itemId || ""
            targetTitle = itemTitle || ""
            statusText = ""
            refreshGrants()
            open()
        }

        function revoke(contactId, displayName) {
            if (!contactId || contactId === "" || targetId === "") return
            if (targetKind === "notebook") {
                DataStore.revokeNotebookShareAccess(targetId, contactId)
            } else {
                DataStore.revokePageShareAccess(targetId, contactId)
            }
            statusText = qsTr("Access revoked for %1").arg(displayName)
            refreshGrants()
        }

        ListModel {
            id: grantsModel
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: sharedWithDialog.targetTitle !== ""
                      ? sharedWithDialog.targetTitle
                      : (sharedWithDialog.targetKind === "notebook" ? qsTr("Notebook") : qsTr("Page"))
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: grantsModel.count === 0
                text: qsTr("This item is not explicitly shared with anyone.")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, 280)
                visible: grantsModel.count > 0
                clip: true
                model: grantsModel
                spacing: 0

                delegate: Rectangle {
                    required property string contactId
                    required property string displayName
                    required property string deviceName
                    required property string accessMode

                    width: ListView.view.width
                    height: Math.max(60, grantRowFlow.implicitHeight)
                    color: "transparent"

                    Flow {
                        id: grantRowFlow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: ThemeManager.spacingSmall

                        ColumnLayout {
                            width: Math.max(
                                       140,
                                       parent.width - 88 - ThemeManager.spacingSmall)
                            spacing: 2

                            Text {
                                Layout.fillWidth: true
                                text: displayName
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }

                            Text {
                                Layout.fillWidth: true
                                text: (deviceName !== "" ? Placeholders.deviceName(deviceName) + " · " : "") + root.shareAccessModeLabel(accessMode)
                                color: ThemeManager.textSecondary
                                font.pixelSize: ThemeManager.fontSizeSmall
                                elide: Text.ElideRight
                            }
                        }

                        Button {
                            width: 88
                            height: 32
                            text: qsTr("Remove")
                            onClicked: sharedWithDialog.revoke(contactId, displayName)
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

            Text {
                Layout.fillWidth: true
                visible: sharedWithDialog.statusText !== ""
                text: sharedWithDialog.statusText
                color: ThemeManager.success
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Button {
                    text: qsTr("Close")
                    onClicked: sharedWithDialog.close()
                }
            }
        }
    }
    
    LazyPopup {
        id: settingsDialog
        objectName: "settingsDialogLoader"
        parentItem: root.contentItem
        component: Component {
            SettingsDialog {
                syncController: appSyncController
                changeDatabase: root.changeLegacyDatabase
                resetData: root.resetWorkspaceData
                developerConsoleEnabled: root.developerConsoleVisible

                onDeveloperConsoleToggleRequested: function(enabled) {
                    root.developerConsoleVisible = enabled
                }
        
                onPairDeviceRequested: {
                    if (!root.databaseActive) return
                    pairingDialog.open()
                }

                onPairUserRequested: {
                    if (!root.databaseActive) return
                    sharedUserPairingDialog.open()
                }
            }
        }
    }

    ThemedDialog {
        id: updateAvailableDialog
        parent: Overlay.overlay
        modal: true
        title: qsTr("Update available")
        standardButtons: Dialog.NoButton
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 420, 420)

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        ColumnLayout {
            width: parent.width
            spacing: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: PlatformInfo.os === "android"
                      ? qsTr("A newer version of Zinc is available on Google Play.")
                      : qsTr("A newer Zinc desktop client is available.")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: PlatformInfo.os !== "android"
                text: qsTr("Current version: %1\nLatest version: %2").arg(AutoUpdater.currentVersion).arg(AutoUpdater.latestVersion)
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                SettingsPages.SettingsButton {
                    text: qsTr("Not now")
                    onClicked: {
                        AutoUpdater.askLater()
                        updateAvailableDialog.close()
                    }
                }

                SettingsPages.SettingsButton {
                    text: qsTr("Don't remind me")
                    onClicked: {
                        AutoUpdater.ignoreLatestVersion()
                        updateAvailableDialog.close()
                    }
                }

                SettingsPages.SettingsButton {
                    text: qsTr("Update")
                    textColor: ThemeManager.accent
                    onClicked: {
                        AutoUpdater.downloadAndInstall()
                        updateAvailableDialog.close()
                    }
                }
            }
        }
    }

    ThemedDialog {
        id: noUpdateDialog
        parent: Overlay.overlay
        modal: true
        title: AutoUpdater.errorString.length > 0 ? qsTr("Update check failed") : qsTr("Zinc is up to date")
        standardButtons: Dialog.Ok
        width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 380, 380)

        Text {
            width: parent.width
            text: AutoUpdater.errorString.length > 0
                  ? AutoUpdater.errorString
                  : qsTr("Current version: %1").arg(AutoUpdater.currentVersion)
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }
    }

    AutoUpdatePromptDialog {
        id: autoUpdatePromptDialog
        objectName: "autoUpdatePromptDialog"
        currentVersion: AutoUpdater.currentVersion
        latestVersion: AutoUpdater.latestVersion
        onAnswered: function(install, remember) {
            AutoUpdater.answerAutoUpdatePrompt(install, remember)
        }
    }

    UpdateRestartDialog {
        id: updateRestartDialog
        objectName: "updateRestartDialog"
        latestVersion: AutoUpdater.latestVersion
        onRestartChosen: AutoUpdater.restartNow()
    }

    ThemedDialog {
        id: updateFailedDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Update failed")
        standardButtons: Dialog.Ok
        width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 380, 380)
        property string message: ""

        Text {
            width: parent.width
            text: updateFailedDialog.message
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }
    }

    Connections {
        target: AutoUpdater
        enabled: root.hostsAppServices

        function onUpdateReady(manual) {
            updateAvailableDialog.open()
        }

        function onUpdateCheckCompleted(manual) {
            if (manual && !AutoUpdater.updateAvailable) {
                noUpdateDialog.open()
            }
        }

        function onAutoUpdatePromptRequested() {
            autoUpdatePromptDialog.open()
        }

        function onUpdateDownloaded() {
            updateRestartDialog.open()
        }

        function onUpdateInstallFailed(message) {
            updateFailedDialog.message = message
            updateFailedDialog.open()
        }

        // Close through the normal path (flush edits, save UI state); the update is
        // installed and Zinc relaunched once the process exits.
        function onRestartRequested() {
            if (!WindowManager.closeOtherWindows(root)) return
            root.close()
            if (!root.visible) Qt.quit()
        }
    }

    ThemedDialog {
        id: repairRequiredDialog
        parent: Overlay.overlay
        modal: true
        title: titleText
        standardButtons: Dialog.NoButton

        property string pairedDeviceId: ""
        property string titleText: qsTr("Re-pair Required")
        property string details: ""
        property bool canRemovePairing: false
        property bool canDismissForVersion: false
        property string mismatchDeviceId: ""
        property string mismatchLocalVersion: ""
        property string mismatchRemoteVersion: ""

        function clearVersionMismatchContext() {
            canDismissForVersion = false
            mismatchDeviceId = ""
            mismatchLocalVersion = ""
            mismatchRemoteVersion = ""
        }

        onClosed: {
            pairedDeviceId = ""
            titleText = qsTr("Re-pair Required")
            details = ""
            canRemovePairing = false
            clearVersionMismatchContext()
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
                                                              : qsTr("The paired device was reset or reinstalled. Re-pairing is required.")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        wrapMode: Text.Wrap
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingSmall

                    Button {
                        text: qsTr("Open Devices")
                        onClicked: {
                            clearRepairRejection(repairRequiredDialog.pairedDeviceId)
                            if (settingsDialog) {
                                settingsDialog.open()
                                if (settingsDialog.item.openDevicesTab) settingsDialog.item.openDevicesTab()
                            }
                            repairRequiredDialog.close()
                        }
                    }

                    Button {
                        text: qsTr("Remove Pairing")
                        visible: repairRequiredDialog.canRemovePairing && DataStore && repairRequiredDialog.pairedDeviceId !== ""
                        onClicked: {
                            rejectRepairUntilManual(repairRequiredDialog.pairedDeviceId)
                            if (repairRequiredDialog.pairedDeviceId !== "") {
                                appSyncController.unpairDevice(repairRequiredDialog.pairedDeviceId)
                            }
                            repairRequiredDialog.close()
                        }
                    }

                    Button {
                        text: qsTr("Close")
                        onClicked: {
                            rejectRepairUntilManual(repairRequiredDialog.pairedDeviceId)
                            repairRequiredDialog.close()
                        }
                    }

                    Button {
                        objectName: "dismissVersionMismatchButton"
                        text: qsTr("Close and don't remind me for this version")
                        visible: repairRequiredDialog.canDismissForVersion && repairRequiredDialog.mismatchDeviceId !== ""
                        onClicked: {
                            SyncPreferences.dismissClientVersionMismatch(
                                repairRequiredDialog.mismatchDeviceId,
                                repairRequiredDialog.mismatchLocalVersion,
                                repairRequiredDialog.mismatchRemoteVersion
                            )
                            repairRequiredDialog.close()
                        }
                    }
                }
            }
        }
    }

    ThemedDialog {
        id: incomingDirectShareDialog
        parent: Overlay.overlay
        modal: true
        title: qsTr("Share Contact Request")
        standardButtons: Dialog.NoButton
        width: Math.min(420, root.width * 0.9)

        property string deviceId: ""
        property string deviceName: ""
        property string userName: ""
        property string host: ""
        property int port: 0
        property string shareChannelId: ""
        property string statusMessage: ""
        // A paired sync device must not land on the unpaired blocklist, which would also stop sync.
        readonly property bool fromPairedDevice: deviceId !== "" && !!DataStore && DataStore.isDevicePaired(deviceId)

        function respond(accepted, blocked, reason) {
            if (!appSyncController || deviceId === "" || shareChannelId === "") return
            const sent = appSyncController.respondToDirectShare(
                deviceId, shareChannelId, DataStore.currentUserName(),
                accepted, blocked, reason)
            if (!sent) {
                statusMessage = qsTr("Could not send the response")
                return
            }
            if (accepted) {
                const trimmedUser = userName.trim()
                const trimmedDevice = deviceName.trim()
                const userIsPlaceholder =
                    trimmedUser === "" || trimmedUser.toLowerCase() === "this device"
                const displayName =
                    userIsPlaceholder && trimmedDevice !== "" && trimmedDevice.toLowerCase() !== "this device"
                        ? trimmedDevice
                        : (trimmedUser !== "" ? trimmedUser : deviceName)
                DataStore.saveSharedContact(
                    deviceId, displayName, deviceName,
                    shareChannelId, host, port)
            }
            if (blocked && !fromPairedDevice) {
                DataStore.removeSharedContact(deviceId)
                DataStore.addUnpairedDevice(deviceId, deviceName, host)
            }
            close()
        }

        onClosed: {
            deviceId = ""
            deviceName = ""
            userName = ""
            host = ""
            port = 0
            shareChannelId = ""
            statusMessage = ""
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusSmall
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: {
                    const trimmedUser = incomingDirectShareDialog.userName.trim()
                    const trimmedDevice = incomingDirectShareDialog.deviceName.trim()
                    const userIsPlaceholder =
                        trimmedUser === "" || trimmedUser.toLowerCase() === "this device"
                    const requester =
                        userIsPlaceholder && trimmedDevice !== "" && trimmedDevice.toLowerCase() !== "this device"
                            ? Placeholders.deviceName(trimmedDevice)
                            : (trimmedUser !== ""
                                ? trimmedUser
                                : Placeholders.deviceName(incomingDirectShareDialog.deviceName))
                    return qsTr("Accepting lets you share selected pages or notebooks with %1. Your full workspace will not be synced.").arg(requester)
                }
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: incomingDirectShareDialog.deviceName !== ""
                text: Placeholders.deviceName(incomingDirectShareDialog.deviceName)
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: incomingDirectShareDialog.statusMessage !== ""
                text: incomingDirectShareDialog.statusMessage
                color: ThemeManager.danger
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Button {
                    text: qsTr("Accept")
                    width: Math.min(130, Math.max(100, parent.width))
                    onClicked: incomingDirectShareDialog.respond(true, false, "")
                }

                Button {
                    text: qsTr("Don't Accept")
                    width: Math.min(130, Math.max(100, parent.width))
                    onClicked: incomingDirectShareDialog.respond(
                                   false, false, "The request was not accepted") // i18n-ignore: reason sent to the peer; not translated (L2.1)
                }

                Button {
                    text: qsTr("Block User")
                    visible: !incomingDirectShareDialog.fromPairedDevice
                    width: Math.min(130, Math.max(100, parent.width))
                    onClicked: incomingDirectShareDialog.respond(
                                   false, true, "The user blocked this request") // i18n-ignore: reason sent to the peer; not translated (L2.1)
                }
            }
        }
    }

    PeerRequestDialog {
        id: incomingPairDialog
        objectName: "incomingPairDialog"
        heading: qsTr("Allow Sync Connection?")
        message: qsTr("Full workspace sync: this device wants to sync all notebooks and pages in your workspace. Allow it only if you recognize the person and device.")

        onClosed: {
            deviceId = ""
            deviceName = ""
            userName = ""
            host = ""
            port = 0
        }

        SettingsPages.DeviceActionButton {
            kind: "primary"
            text: qsTr("Allow")
            touchSized: incomingPairDialog.compact
            width: incomingPairDialog.actionWidth(implicitWidth)
            onClicked: {
                const session = DataStore.attachmentSessionId
                const id = incomingPairDialog.deviceId
                const host = incomingPairDialog.host
                const port = incomingPairDialog.port
                if (DataStore && id !== "") {
                    const name = incomingPairDialog.deviceName && incomingPairDialog.deviceName !== ""
                        ? incomingPairDialog.deviceName
                        : "Paired device" // stored device name; not translated
                    DataStore.savePairedDevice(id, name)
                    if (DataStore.attachmentSessionId !== session) return
                    if (host && host !== "" && port > 0) {
                        DataStore.updatePairedDeviceEndpoint(id, host, port)
                    }
                }
                if (DataStore.attachmentSessionId !== session) return
                if (appSyncController && id !== "") {
                    appSyncController.approvePeer(id, true)
                }
                incomingPairDialog.close()
            }
        }

        SettingsPages.DeviceActionButton {
            kind: "secondary"
            text: qsTr("Reject")
            touchSized: incomingPairDialog.compact
            width: incomingPairDialog.actionWidth(implicitWidth)
            onClicked: {
                if (appSyncController && incomingPairDialog.deviceId !== "") {
                    rejectRepairUntilManual(incomingPairDialog.deviceId)
                    appSyncController.approvePeer(incomingPairDialog.deviceId, false)
                }
                incomingPairDialog.close()
            }
        }
    }

    PeerRequestDialog {
        id: incomingHostnamePairDialog
        objectName: "incomingHostnamePairDialog"
        heading: qsTr("Workspace Sync Pairing Request")
        message: qsTr("Full workspace sync: accepting pairs the two devices so all notebooks and pages in this workspace merge and stay in sync.")

        onClosed: {
            deviceId = ""
            deviceName = ""
            userName = ""
            host = ""
            port = 0
        }

        SettingsPages.DeviceActionButton {
            kind: "primary"
            text: qsTr("Accept")
            touchSized: incomingHostnamePairDialog.compact
            width: incomingHostnamePairDialog.actionWidth(implicitWidth)
            onClicked: {
                const session = DataStore.attachmentSessionId
                const id = incomingHostnamePairDialog.deviceId
                if (appSyncController && id !== "" && appSyncController.sendPairingResponse) {
                    appSyncController.sendPairingResponse(id, true, "")
                }
                if (DataStore.attachmentSessionId !== session) return

                // Save the pairing; trust follows it, so sync needs no restart.
                if (DataStore && id !== "") {
                    const name = incomingHostnamePairDialog.deviceName && incomingHostnamePairDialog.deviceName !== ""
                        ? incomingHostnamePairDialog.deviceName
                        : "Paired device" // stored device name; not translated
                    DataStore.savePairedDevice(id, name)
                    if (DataStore.attachmentSessionId !== session) return
                    if (incomingHostnamePairDialog.host && incomingHostnamePairDialog.host !== "" && incomingHostnamePairDialog.port > 0) {
                        DataStore.updatePairedDeviceEndpoint(id, incomingHostnamePairDialog.host, incomingHostnamePairDialog.port)
                    }
                }
                if (DataStore.attachmentSessionId !== session) return
                if (appSyncController && id !== "") {
                    appSyncController.approvePeer(id, true)
                }

                incomingHostnamePairDialog.close()
            }
        }

        SettingsPages.DeviceActionButton {
            kind: "secondary"
            text: qsTr("Don't Accept")
            touchSized: incomingHostnamePairDialog.compact
            width: incomingHostnamePairDialog.actionWidth(implicitWidth)
            onClicked: {
                const id = incomingHostnamePairDialog.deviceId
                if (appSyncController && id !== "" && appSyncController.sendPairingResponse) {
                    appSyncController.sendPairingResponse(
                        id, false, "The request was not accepted") // reason sent to the peer; not translated (L2.1)
                }
                incomingHostnamePairDialog.close()
            }
        }

        SettingsPages.DeviceActionButton {
            kind: "danger"
            text: qsTr("Block Device")
            touchSized: incomingHostnamePairDialog.compact
            width: incomingHostnamePairDialog.actionWidth(implicitWidth)
            onClicked: {
                const id = incomingHostnamePairDialog.deviceId
                if (appSyncController && id !== "" && appSyncController.sendPairingResponse) {
                    appSyncController.sendPairingResponse(
                        id, false, "This device is blocked") // reason sent to the peer; not translated (L2.1)
                }
                if (DataStore && id !== "") {
                    DataStore.addUnpairedDevice(
                        id,
                        incomingHostnamePairDialog.deviceName,
                        incomingHostnamePairDialog.host)
                }
                if (appSyncController && id !== "") {
                    appSyncController.approvePeer(id, false)
                }
                incomingHostnamePairDialog.close()
            }
        }
    }

    // Peers older than the user-name field in Hello/pairing requests are still known by discovery.
    function peerUserName(deviceId, announcedUserName) {
        const announced = (announcedUserName || "").trim()
        if (announced !== "") return announced
        return PairingLogic.discoveredUserName(appSyncController ? appSyncController.discoveredPeers : [], deviceId)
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
        if (root.hostsAppServices) LiveDocuments.registerNavigationHost(root)
        if (root.debugUi) {
            console.log("DEBUG_UI: Main startup",
                        "isMobile=", root.isMobile,
                        "syncDisabled=", root.syncDisabled,
                        "args=", Qt.application.arguments.join(" "))
        }
        root.logWindowGeometryStartupState()
        // A New Window is placed beside the window it came from.
        if (root.hostsAppServices) root.restoreWindowGeometry()
        root.restorePageTreeSidebarWidth()
        if (DataStore) {
            DataStore.initialize()
        }
        if (DataStore && DataStore.editorMode) {
            root.editorMode = DataStore.editorMode()
        }
        root.refreshFullWidthPages()
        if (!syncDisabled) {
            tryStartSync()
            root.beginStartupSyncPendingIfPaired()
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
        if ((!isMobile || PlatformInfo.os === "android")
                && AutoUpdater.supported
                && root.hostsAppServices
                && Qt.application.name !== "zinc_qml_tests") {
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
            if (payload.sessionId !== DataStore.attachmentSessionId) return
            if (!DataStore.setLastViewedCursor) return
            if (!payload.pageId || payload.pageId === "") return
            DataStore.setLastViewedCursor(payload.pageId, payload.blockIndex, payload.cursorPos)
        }
    }

    function scheduleCursorPersist(pageId, blockIndex, cursorPos) {
        if (root.workspaceChanging) return
        if (!DataStore || !DataStore.setLastViewedCursor) return
        if (!pageId || pageId === "") return
        root.pendingCursorPersist = { pageId: pageId, blockIndex: blockIndex, cursorPos: cursorPos,
                                      sessionId: DataStore.attachmentSessionId }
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

    function menuShortcutLabel(text, shortcut) {
        return root.isMobile || !shortcut ? text : text + "    " + shortcut
    }

    function refreshFullWidthPages() {
        const ids = DataStore && DataStore.isReady() ? DataStore.fullWidthPageIds() : []
        const next = {}
        for (let i = 0; i < ids.length; i++) next[ids[i]] = true
        root.fullWidthPageIds = next
    }

    function pageFullWidth(pageId) {
        return !!pageId && !!root.fullWidthPageIds[pageId]
    }

    function canSetPageFullWidth(pageId) {
        if (!pageId || !DataStore || DataStore.isFilePageId(pageId)) return false
        const page = root.pageById(pageId)
        return !!page && !!page.pageId && !page.isReadOnly
    }

    function togglePageFullWidth(pageId) {
        if (!root.canSetPageFullWidth(pageId)) return
        DataStore.setPageFullWidth(pageId, !root.pageFullWidth(pageId))
        root.refreshFullWidthPages()
    }

    function editorModeToggleLabel() {
        //: two-letter button labels for the Hybrid and Markdown editor modes
        return root.editorMode === 1 ? qsTr("Hy") : qsTr("MD")
    }

    function workspaceEditorCaches() {
        const caches = root.mobileEditorPageItem ? root.mobileEditorPageItem.editorCaches.slice() : []
        caches.push(desktopBlockEditorCache, desktopMarkdownEditorCache)
        for (const window of Object.values(root.poppedEditorWindowObjects)) {
            caches.push(...window.editorCaches)
        }
        return caches
    }

    function flushAllEditors() {
        for (const pageId of Object.keys(root.pendingTitleEdits)) {
            const title = root.pendingTitleEdits[pageId]
            const page = DataStore.getPage(pageId)
            if (page.pageId && page.title !== title && !DataStore.renamePage(pageId, title)) return false
            delete root.pendingTitleEdits[pageId]
        }
        return root.workspaceEditorCaches().every(cache => cache.flushAll())
    }

    function openWorkspace(folder) { return root.changeWorkspace(folder, false) }
    function closeWorkspace() { return root.changeWorkspace(null, true) }

    function flushWorkspaceEdits() {
        root.workspaceError = ""
        if (pageTree && !pageTree.commitInlineEdit()) return false
        if (root.mobilePageTreeItem && !root.mobilePageTreeItem.commitInlineEdit()) return false
        if (root.workspaceError || !root.flushAllEditors() || !DataStore.capturePageHistory()) return false
        return true
    }

    // Creates a subpage of the editor's page from a template and links it where the slash command was typed.
    function createChildPageFromTemplateInline(editor, templatePageId, blockIndex, replaceStart, replaceEnd) {
        if (!editor || !editor.pageId || !templatePageId) return ""
        const newId = pageTree.createPageFromTemplate(editor.pageId, "", templatePageId, { selectAfterCreate: false })
        if (!newId || newId === "") return ""
        const created = DataStore && DataStore.getPage ? DataStore.getPage(newId) : null
        const actualTitle = created && created.title ? created.title : Placeholders.untitledPage
        if (editor.insertPageLinkAt) editor.insertPageLinkAt(blockIndex, replaceStart, replaceEnd, newId, actualTitle)
        if (GeneralPreferences.jumpToNewPageOnCreate) root.navigateToPage(newId, { focusTarget: "content" })
        return newId
    }

    function returnToMobilePages() {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
        root.persistShutdownUiState("mobile-close-pop-editor")
        if (mobileStack) mobileStack.pop()
        return true
    }

    function changeLegacyDatabase(action, location, fileName) {
        if (DataStore.workspaceMode) return false
        if (["open", "create", "move", "close"].indexOf(action) < 0) return false
        return root.changeWorkspace(null, false, function() {
            if (action === "open") return DataStore.openDatabaseFile(location)
            if (action === "create") return DataStore.createNewDatabase(location, fileName)
            if (action === "move") return DataStore.moveDatabaseToFolder(location)
            return DataStore.closeDatabase()
        })
    }

    function resetWorkspaceData() {
        if (!root.databaseActive) return false
        return root.changeWorkspace(null, false, function() { return DataStore.resetDatabase() })
    }

    // Closes without the exit transition so a stale prompt cannot be acted on mid-animation.
    function dismissPopupImmediately(popup) {
        const transition = popup.exit
        popup.exit = null
        popup.close()
        popup.exit = transition
    }

    function changeWorkspace(folder, closing, storageChange) {
        if (DataStore.documentImportBusy) {
            root.workspaceError = qsTr("Cancel or finish the current file operation before changing workspaces.")
            return false
        }
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
        // The other windows show the old workspace; this one becomes the only (hosting) window.
        if (!WindowManager.closeOtherWindows(root)) {
            root.workspaceError = qsTr("Close the other Zinc windows before changing workspaces.")
            return false
        }
        root.persistShutdownUiState("workspace-change")
        cursorPersistTimer.stop()
        const cursor = root.pendingCursorPersist
        if (cursor && cursor.sessionId === DataStore.attachmentSessionId)
            DataStore.setLastViewedCursor(cursor.pageId, cursor.blockIndex, cursor.cursorPos)
        root.pendingCursorPersist = null
        root.workspaceChanging = true
        presenceTimer.stop()
        appSyncController.shutdownWorkspaceSession()
        // Shutdown cancels these requests even if the selection commit rolls back.
        // A surviving pairing dialog would also suppress restarting the old session.
        for (const dialog of [pairingDialog, sharedUserPairingDialog, incomingPairDialog,
                              incomingHostnamePairDialog, incomingDirectShareDialog]) root.dismissPopupImmediately(dialog)
        const changed = storageChange ? storageChange()
                                    : closing ? DataStore.closeAndRememberWorkspace() : DataStore.openAndRememberWorkspace(folder)
        if (changed) {
            root.workspaceUiGeneration += 1
            for (const cache of root.workspaceEditorCaches()) cache.clear()
            // The live-document registry follows the editors: no endpoint of the old workspace survives.
            LiveDocuments.clear()
            root.currentPage = null
            root.editorTabs = []
            root.poppedEditorTabs = []
            root.closedEditorTabs = []
            root.activeEditorTabId = ""
            root.activeSecondaryEditorWindowId = ""
            root.editorCursorStates = ({})
            root.editorTabHistoryById = ({})
            root.pendingTitleEdits = ({})
            root.pendingStartupCursorHint = null
            root.pendingSearchBlockIndex = -1
            root.pendingSearchBlockId = ""
            root.pendingShareTarget = null
            root.pendingSyncConflicts = []
            root.localCursorPageId = ""
            root.localCursorBlockIndex = -1
            root.localCursorPos = -1
            root.localTitlePreviewPageId = ""
            root.localTitlePreviewValue = ""
            root.resetSyncSessionState()
            for (const dialog of [syncConflictDialog, repairRequiredDialog, shareTargetDialog,
                                  sharedWithDialog, searchDialog, pagePickerDialog]) dialog.close()
            while (mobileStack && mobileStack.depth > 1) mobileStack.pop()
            root.mobilePagesList = DataStore.getAllPages()
            root.mobilePagesListRefreshDeferred = false
            root.refreshFullWidthPages()
            root.startupPageAppliedDesktop = false
            root.startupPageAppliedMobile = false
            root.editorTabLayoutRestored = false
            root.restoredEditorTabsReady = false
            root.restorePageTreeSidebarWidth()
        }
        if (root.databaseActive) appSyncController.dataStore = DataStore
        root.workspaceChanging = false
        if (changed && root.databaseActive) {
            root.applyStartupPageDesktop()
            root.applyStartupPageMobile()
        }
        root.tryStartSync()
        return changed
    }

    function releaseEditorCaches() {
        if (!root.flushAllEditors()) return false
        for (const cache of root.workspaceEditorCaches()) cache.clear()
        return true
    }

    function switchEditorMode() {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
        const pageId = root.currentPage ? root.currentPage.id : ""
        if (root.editorMode === 0) {
            persistEditorMode(1)
            if (pageId && desktopMarkdownEditorCache) {
                desktopMarkdownEditorCache.loadPage(pageId)
                scheduleLater(() => markdownEditor.focusContent && markdownEditor.focusContent())
            }
            return true
        }

        persistEditorMode(0)
        if (pageId && desktopBlockEditorCache) {
            desktopBlockEditorCache.loadPage(pageId)
            scheduleLater(() => root.applyPendingStartupFocusIfAny(blockEditor, pageId))
        }
        return true
    }

    function focusActiveEditor(target) {
        if (isMobile) {
            if (root.mobileEditorPageItem) root.mobileEditorPageItem.focusEditorContent(target)
            return
        }
        if (root.editorMode === 1) {
            if (markdownEditor && markdownEditor.focusContent) {
                if (target === "title") markdownEditor.focusTitleAtEnd()
                else markdownEditor.focusContent(target === "content")
            }
            return
        }
        if (blockEditor && blockEditor.focusContent) {
            if (target === "title") blockEditor.focusTitleAtEnd()
            else blockEditor.focusContent(target === "content")
        }
    }

    function loadCurrentPageInActiveEditor(pageId) {
        if (!pageId || pageId === "") return
        if (root.debugSearchUi) {
            console.log("SEARCHUI: loadCurrentPageInActiveEditor pageId=", pageId, "editorMode=", root.editorMode)
        }
        if (root.editorMode === 1) {
            if (desktopMarkdownEditorCache) {
                desktopMarkdownEditorCache.loadPage(pageId)
                if (root.debugSearchUi) {
                    console.log("SEARCHUI: markdownEditor.loadPage done pageId=", pageId)
                }
                scheduleLater(() => markdownEditor.focusContent && markdownEditor.focusContent())
            }
            return
        }
        if (desktopBlockEditorCache) {
            desktopBlockEditorCache.loadPage(pageId)
            if (root.debugSearchUi) {
                console.log("SEARCHUI: blockEditor.loadPage done pageId=", pageId)
            }
            scheduleLater(() => root.applyPendingStartupFocusIfAny(blockEditor, pageId))
        }
    }

    function loadCurrentPageInMobileEditor(pageId) {
        if (!pageId || pageId === "") return false
        if (root.mobileEditorPageItem && root.mobileEditorPageItem.loadPageInMobileEditor) {
            return root.mobileEditorPageItem.loadPageInMobileEditor(pageId)
        }
        if (mobileStack && mobileStack.currentItem && mobileStack.currentItem.loadPageInMobileEditor) {
            return mobileStack.currentItem.loadPageInMobileEditor(pageId)
        }
        return false
    }

    function previewPageTitleInTrees(pageId, newTitle) {
        if (root.workspaceChanging) return
        if (!pageId || pageId === "" || (DataStore && DataStore.isFilePageId(pageId))) return
        root.pendingTitleEdits[pageId] = newTitle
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

    // For labels only: editors get displayPageTitle, which keeps the stored "Untitled".
    function pageTitleLabel(pageId, fallbackTitle) {
        return Placeholders.pageTitle(root.displayPageTitle(pageId, fallbackTitle))
    }

    // Editors mutate currentPage.title in place while typing, which bindings can't see;
    // reading the local preview makes header bindings re-evaluate on edit and on commit.
    //: shown in place of a missing device ID, workspace, host or version
    function unknownValueLabel() { return qsTr("unknown") }

    function peerLabel(deviceId, deviceName) {
        //: %1 is a device ID, %2 the device name
        return deviceName ? qsTr("%1 (%2)").arg(deviceId).arg(deviceName) : deviceId
    }

    function shareAccessModeLabel(mode) {
        //: share access mode, shown lowercase after a user name
        return mode === "edit" ? qsTr("edit") : qsTr("view")
    }

    function currentPageDisplayTitle() {
        if (!root.currentPage) return ""
        if (root.localTitlePreviewPageId === root.currentPage.id) return Placeholders.pageTitle(root.localTitlePreviewValue)
        return root.pageTitleLabel(root.currentPage.id, root.currentPage.title)
    }

    function tabLogTitle(tabOrTitle) {
        if (!tabOrTitle) return ""
        if (typeof tabOrTitle === "string") return tabOrTitle
        return root.displayPageTitle(tabOrTitle.pageId || "", tabOrTitle.title || tabOrTitle.pageId || "")
    }

    function commitPageTitleInTrees(pageId, newTitle) {
        if (root.workspaceChanging) return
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
        const page = root.pageById(pageId)
        return !!page && !(page.isIncomingSharedPage && page.shareState === "revoked")
    }

    function editorTabForPage(page, fallbackId) {
        const id = page && (page.pageId || page.id || fallbackId) ? (page.pageId || page.id || fallbackId) : ""
        if (id === "") return null
        return {
            tabId: "tab-" + id + "-" + Date.now() + "-" + Math.floor(Math.random() * 1000000),
            pageId: id,
            title: page.title || Placeholders.untitledPage,
            icon: page.icon || "📄",
            createdAt: page.createdAt || "",
            updatedAt: page.updatedAt || ""
        }
    }

    function poppedEditorWindowForTab(tab) {
        if (!tab) return null
        return {
            windowId: "popped-" + tab.tabId,
            activeTabId: tab.tabId,
            windowWidth: 900,
            windowHeight: 640,
            tabs: [tab]
        }
    }

    function normalizedPoppedEditorWindow(entry) {
        if (!entry) return null
        if (entry.tabs) return entry
        return root.poppedEditorWindowForTab(entry)
    }

    function poppedWindowTabs(windowEntry) {
        const normalized = root.normalizedPoppedEditorWindow(windowEntry)
        return normalized && normalized.tabs ? normalized.tabs : []
    }

    function activePoppedEditorTab(windowEntry) {
        const normalized = root.normalizedPoppedEditorWindow(windowEntry)
        const tabs = root.poppedWindowTabs(normalized)
        if (tabs.length === 0) return null
        for (let i = 0; i < tabs.length; i++) {
            if (tabs[i] && tabs[i].tabId === normalized.activeTabId) return tabs[i]
        }
        return tabs[0]
    }

    function updatePoppedEditorWindow(windowId, tabs, activeTabId) {
        const windows = root.poppedEditorTabs || []
        const out = []
        let updated = false
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (!win || win.windowId !== windowId) {
                if (win) out.push(win)
                continue
            }
            updated = true
            if (tabs.length > 0) {
                out.push({
                    windowId: win.windowId,
                    activeTabId: activeTabId || tabs[0].tabId,
                    windowWidth: win.windowWidth || 900,
                    windowHeight: win.windowHeight || 640,
                    windowX: win.windowX,
                    windowY: win.windowY,
                    tabs: tabs
                })
            }
        }
        if (!updated && tabs.length > 0) {
            out.push({
                windowId: windowId,
                activeTabId: activeTabId || tabs[0].tabId,
                windowWidth: 900,
                windowHeight: 640,
                tabs: tabs
            })
        }
        root.poppedEditorTabs = out
        root.poppedEditorRevision += 1
    }

    function activeEditorTabIndex() {
        const tabs = root.editorTabs || []
        for (let i = 0; i < tabs.length; i++) {
            if (tabs[i] && tabs[i].tabId === root.activeEditorTabId) return i
        }
        return tabs.length > 0 ? 0 : -1
    }

    function setCurrentPageFromEditorTab(tab) {
        if (!tab || !tab.pageId || tab.pageId === "") return false
        const page = root.pageById(tab.pageId)
        if (!page) return false
        root.currentPage = root.currentPageFromPage(page, tab.pageId)
        if (pageTree) pageTree.selectedPageId = tab.pageId
        if (typeof mobilePageTree !== "undefined" && mobilePageTree) mobilePageTree.selectedPageId = tab.pageId
        if (isMobile) {
            root.loadCurrentPageInMobileEditor(tab.pageId)
        } else {
            root.loadCurrentPageInActiveEditor(tab.pageId)
        }
        return true
    }

    function setActiveEditorTabPage(pageId) {
        const page = root.pageById(pageId)
        if (!page) return
        const tabs = (root.editorTabs || []).slice()
        let idx = root.activeEditorTabIndex()
        if (idx < 0) {
            const tab = root.editorTabForPage(page, pageId)
            if (!tab) return
            root.editorTabs = [tab]
            root.activeEditorTabId = tab.tabId
            return
        }
        const current = tabs[idx] || ({})
        tabs[idx] = {
            tabId: current.tabId || root.editorTabForPage(page, pageId).tabId,
            pageId: pageId,
            title: page.title || Placeholders.untitledPage,
            icon: page.icon || "📄",
            createdAt: page.createdAt || "",
            updatedAt: page.updatedAt || ""
        }
        root.editorTabs = tabs
        root.activeEditorTabId = tabs[idx].tabId
    }

    function openPageInNewTab(pageId) {
        const page = root.pageById(pageId)
        if (!page) return false
        const tab = root.editorTabForPage(page, pageId)
        if (!tab) return false
        root.editorTabs = (root.editorTabs || []).concat([tab])
        root.activeEditorTabId = tab.tabId
        return root.setCurrentPageFromEditorTab(tab)
    }

    // Invoked by LiveDocumentRegistry::openPage (application API `pages.open`).
    function openPageFromApi(pageId, newTab) {
        return newTab ? root.openPageInNewTab(pageId) : root.navigateToPage(pageId)
    }

    function openCurrentPageInNewTab() {
        const pageId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        if (pageId === "") return false
        return root.openPageInNewTab(pageId)
    }

    function openCurrentPageInActiveWindow() {
        if (root.activeSecondaryEditorWindowId !== "") {
            const tab = root.activePoppedEditorTabByWindowId(root.activeSecondaryEditorWindowId)
            const pageId = tab && tab.pageId ? tab.pageId : ""
            root.debugUiLog("open tab shortcut", "secondary", root.tabLogTitle(tab))
            return pageId !== "" && root.openPoppedPageInNewTab(pageId, root.activeSecondaryEditorWindowId)
        }
        root.debugUiLog("open tab shortcut", "main")
        return root.openCurrentPageInNewTab()
    }

    function activePoppedEditorTabByWindowId(windowId) {
        const windows = root.poppedEditorTabs || []
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (win && win.windowId === windowId) return root.activePoppedEditorTab(win)
        }
        return null
    }

    function openPoppedPageInNewTab(pageId, windowId) {
        const page = root.pageById(pageId)
        if (!page) return false
        const tab = root.editorTabForPage(page, pageId)
        if (!tab) return false
        const targetWindowId = windowId || root.activeSecondaryEditorWindowId || ""
        if (targetWindowId !== "") {
            const windows = root.poppedEditorTabs || []
            for (let i = 0; i < windows.length; i++) {
                const win = root.normalizedPoppedEditorWindow(windows[i])
                if (!win || win.windowId !== targetWindowId) continue
                root.updatePoppedEditorWindow(win.windowId, (win.tabs || []).concat([tab]), tab.tabId)
                root.activeSecondaryEditorWindowId = win.windowId
                root.debugUiLog("open secondary tab", root.tabLogTitle(tab))
                return true
            }
        }
        const newWindow = root.poppedEditorWindowForTab(tab)
        root.poppedEditorTabs = (root.poppedEditorTabs || []).concat([newWindow])
        root.activeSecondaryEditorWindowId = newWindow.windowId
        root.debugUiLog("open new secondary window", root.tabLogTitle(tab))
        return true
    }

    function activateEditorTab(tabId) {
        const tabs = root.editorTabs || []
        for (let i = 0; i < tabs.length; i++) {
            const tab = tabs[i]
            if (!tab || tab.tabId !== tabId) continue
            root.activeEditorTabId = tabId
            return root.setCurrentPageFromEditorTab(tab)
        }
        return false
    }

    function closeEditorTab(tabId) {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
        const tabs = root.editorTabs || []
        if (tabs.length <= 1) return false
        let removedIndex = -1
        const remaining = []
        for (let i = 0; i < tabs.length; i++) {
            if (tabs[i] && tabs[i].tabId === tabId) {
                removedIndex = i
            } else {
                remaining.push(tabs[i])
            }
        }
        if (removedIndex < 0) return false
        root.closedEditorTabs = root.closedEditorTabs.concat([{ tab: tabs[removedIndex], index: removedIndex }])
        root.editorTabs = remaining
        if (tabId === root.activeEditorTabId) {
            const next = remaining[Math.min(removedIndex, remaining.length - 1)]
            if (next) root.activateEditorTab(next.tabId)
        }
        return true
    }

    function reopenClosedEditorTab() {
        while (root.closedEditorTabs.length > 0) {
            const closed = root.closedEditorTabs[root.closedEditorTabs.length - 1]
            root.closedEditorTabs = root.closedEditorTabs.slice(0, -1)
            if (!root.pageById(closed.tab.pageId)) continue
            root.editorTabs = root.insertTabAt(root.editorTabs, closed.tab, Math.min(closed.index, root.editorTabs.length))
            return root.activateEditorTab(closed.tab.tabId)
        }
        return false
    }

    function closeActiveEditorTab() {
        if (!root.activeEditorTabId || root.activeEditorTabId === "") return false
        const tabs = root.editorTabs || []
        if (tabs.length <= 1) return false
        return root.closeEditorTab(root.activeEditorTabId)
    }

    function cycleEditorTabs(direction) {
        const tabs = root.editorTabs || []
        if (tabs.length <= 1) return false
        let idx = root.activeEditorTabIndex()
        if (idx < 0) idx = 0
        const delta = direction < 0 ? -1 : 1
        const nextIndex = (idx + delta + tabs.length) % tabs.length
        const next = tabs[nextIndex]
        if (!next || !root.activateEditorTab(next.tabId)) return false
        scheduleLater(() => root.focusActiveEditor())
        return true
    }

    function popOutEditorTab(tabId) {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
        const tabs = root.editorTabs || []
        let target = null
        const remaining = []
        for (let i = 0; i < tabs.length; i++) {
            const tab = tabs[i]
            if (tab && tab.tabId === tabId) {
                target = tab
            } else {
                remaining.push(tab)
            }
        }
        if (!target) return false
        const poppedWindow = root.poppedEditorWindowForTab(target)
        root.poppedEditorTabs = (root.poppedEditorTabs || []).concat([poppedWindow])
        root.activeSecondaryEditorWindowId = poppedWindow.windowId
        root.editorTabs = remaining
        root.debugUiLog("pop out tab", root.tabLogTitle(target))
        if (root.activeEditorTabId === tabId) {
            const next = remaining.length > 0 ? remaining[Math.min(tabs.length - 1, remaining.length - 1)] : null
            if (next) {
                root.activateEditorTab(next.tabId)
            } else {
                root.activeEditorTabId = ""
            }
        }
        return true
    }

    function popOutActiveEditorTab() {
        if (!root.activeEditorTabId || root.activeEditorTabId === "") return false
        return root.popOutEditorTab(root.activeEditorTabId)
    }

    function popInEditorTab(tabId) {
        return root.popInEditorTabAtIndex(tabId, (root.editorTabs || []).length)
    }

    function popInEditorTabAtIndex(tabId, insertIndex) {
        const removed = root.removePoppedEditorTab(tabId)
        const target = removed.tab
        if (!target) return false
        root.editorTabs = root.insertTabAt(root.editorTabs || [], target, insertIndex)
        root.activeEditorTabId = target.tabId
        root.debugUiLog("pop in tab", tabId, "index", insertIndex)
        return root.setCurrentPageFromEditorTab(target)
    }

    function closePoppedEditorTab(tabId) {
        const removed = root.removePoppedEditorTab(tabId)
        if (removed.tab) root.closedEditorTabs = root.closedEditorTabs.concat([{ tab: removed.tab, index: root.editorTabs.length }])
        root.debugUiLog("close popped tab", root.tabLogTitle(removed.tab), "removed", !!removed.tab)
        return !!removed.tab
    }

    function closePoppedEditorWindow(windowId) {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
        const windows = root.poppedEditorTabs || []
        const out = []
        let removed = false
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (win && win.windowId === windowId) {
                root.closedEditorTabs = root.closedEditorTabs.concat(win.tabs.map(tab => ({ tab: tab, index: root.editorTabs.length })))
                removed = true
            } else if (win) {
                out.push(win)
            }
        }
        root.poppedEditorTabs = out
        if (root.activeSecondaryEditorWindowId === windowId) root.activeSecondaryEditorWindowId = ""
        root.debugUiLog("close popped window", removed ? "removed" : "not found")
        return removed
    }

    function activatePoppedEditorTab(windowId, tabId) {
        const win = root.poppedEditorWindowById(windowId)
            if (!win || root.indexOfEditorTab(win.tabs || [], tabId) < 0) return false
            win.activeTabId = tabId
            root.poppedEditorRevision += 1
            root.activeSecondaryEditorWindowId = windowId
        root.debugUiLog("activate secondary tab", root.tabLogTitle(win.tabs[root.indexOfEditorTab(win.tabs || [], tabId)]))
            return true
        }

    function cyclePoppedEditorTabs(windowId, direction) {
        const win = root.poppedEditorWindowById(windowId)
        if (!win || !win.tabs || win.tabs.length <= 1) return false
        let idx = root.indexOfEditorTab(win.tabs, win.activeTabId)
        if (idx < 0) idx = 0
        const delta = direction < 0 ? -1 : 1
        const next = win.tabs[(idx + delta + win.tabs.length) % win.tabs.length]
        return next ? root.activatePoppedEditorTab(windowId, next.tabId) : false
    }

    function removeEditorTabFromList(source, tabId) {
        let target = null
        const remaining = []
        for (let i = 0; i < source.length; i++) {
            const tab = source[i]
            if (tab && tab.tabId === tabId) {
                target = tab
            } else {
                remaining.push(tab)
            }
        }
        return { tab: target, remaining: remaining }
    }

    function removePoppedEditorTab(tabId) {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) return { tab: null, windowId: "" }
        let target = null
        let sourceWindowId = ""
        const windows = root.poppedEditorTabs || []
        const remainingWindows = []
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (!win) continue
            const result = root.removeEditorTabFromList(win.tabs || [], tabId)
            if (result.tab) {
                target = result.tab
                sourceWindowId = win.windowId
                if (result.remaining.length > 0) {
                    const nextActive = win.activeTabId === tabId
                        ? result.remaining[0].tabId
                        : win.activeTabId
                    remainingWindows.push({
                        windowId: win.windowId,
                        activeTabId: nextActive,
                        windowWidth: win.windowWidth || 900,
                        windowHeight: win.windowHeight || 640,
                        windowX: win.windowX,
                        windowY: win.windowY,
                        tabs: result.remaining
                    })
                }
            } else {
                remainingWindows.push(win)
            }
        }
        root.poppedEditorTabs = remainingWindows
        if (root.activeSecondaryEditorWindowId === sourceWindowId && !root.poppedEditorWindowById(sourceWindowId)) {
            root.activeSecondaryEditorWindowId = ""
        }
        return { tab: target, windowId: sourceWindowId }
    }

    function poppedEditorWindowById(windowId) {
        const windows = root.poppedEditorTabs || []
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (win && win.windowId === windowId) return win
        }
        return null
    }

    function indexOfEditorTab(source, tabId) {
        for (let i = 0; i < source.length; i++) {
            if (source[i] && source[i].tabId === tabId) return i
        }
        return -1
    }

    function insertTabBefore(source, tab, beforeTabId) {
        const out = []
        let inserted = false
        for (let i = 0; i < source.length; i++) {
            const current = source[i]
            if (!inserted && current && current.tabId === beforeTabId) {
                out.push(tab)
                inserted = true
            }
            out.push(current)
        }
        if (!inserted) out.push(tab)
        return out
    }

    function insertTabAt(source, tab, insertIndex) {
        const out = []
        const index = Math.max(0, Math.min(source.length, insertIndex))
        for (let i = 0; i < source.length; i++) {
            if (i === index) out.push(tab)
            out.push(source[i])
        }
        if (index >= source.length) out.push(tab)
        return out
    }

    function globalPointInItem(item, globalX, globalY) {
        if (!item || !item.visible) return false
        const topLeft = item.mapToGlobal(0, 0)
        return globalX >= topLeft.x && globalX <= topLeft.x + item.width
            && globalY >= topLeft.y && globalY <= topLeft.y + item.height
    }

    function globalPointInMainEditorTabBar(globalX, globalY) {
        if (typeof editorTabDropArea === "undefined") return false
        if (editorPointerController && editorPointerController.cursorIsInsideItem) {
            return editorPointerController.cursorIsInsideItem(editorTabDropArea)
        }
        return root.globalPointInItem(editorTabDropArea, globalX, globalY)
    }

    function cursorIsInsideMainWindow() {
        if (editorPointerController && editorPointerController.cursorIsInsideWindow) {
            return editorPointerController.cursorIsInsideWindow(root)
        }
        const global = root.currentCursorGlobalPoint(null, 0, 0)
        return global.x >= x && global.x <= x + width
            && global.y >= y && global.y <= y + height
    }

    function globalPointToMainEditorTabFlow(globalX, globalY) {
        if (typeof editorTabFlow === "undefined") return ({ x: 0, y: 0 })
        if (editorPointerController && editorPointerController.cursorPositionInItem) {
            const local = editorPointerController.cursorPositionInItem(editorTabFlow)
            if (local) return ({ x: local.x, y: local.y })
        }
        const topLeft = editorTabFlow.mapToGlobal(0, 0)
        return ({ x: globalX - topLeft.x, y: globalY - topLeft.y })
    }

    function poppedEditorWindowIdAtGlobalPoint(globalX, globalY) {
        const windows = root.poppedEditorTabs || []
        const bounds = root.poppedEditorWindowGlobalBounds || {}
        const windowObjects = root.poppedEditorWindowObjects || {}
        root.debugUiLog("tab global release", globalX, globalY, "secondary windows", windows.length)
        for (let i = windows.length - 1; i >= 0; i--) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (!win || !win.windowId) continue
            const windowObject = windowObjects[win.windowId]
            const cursorOverWindow = editorPointerController && editorPointerController.cursorIsOverWindow
                ? editorPointerController.cursorIsOverWindow(windowObject)
                : false
            const cursorInsideWindow = editorPointerController && editorPointerController.cursorIsInsideWindow
                ? editorPointerController.cursorIsInsideWindow(windowObject)
                : false
            root.debugUiLog("tab top-level hit-test secondary window", win.windowId,
                "registered", !!windowObject,
                "cursorOver", cursorOverWindow,
                "cursorInside", cursorInsideWindow)
            if (cursorOverWindow || cursorInsideWindow) return win.windowId

            const geometry = bounds[win.windowId] || root.poppedEditorWindowGeometryFor(win.windowId)
            if (geometry.x === undefined || geometry.y === undefined) {
                root.debugUiLog("tab hit-test skipped secondary window", win.windowId, "missing bounds")
                continue
            }
            const width = geometry.width || 900
            const height = geometry.height || 640
            const contains = globalX >= geometry.x && globalX <= geometry.x + width
                && globalY >= geometry.y && globalY <= geometry.y + height
            root.debugUiLog("tab hit-test secondary window", win.windowId,
                "bounds", geometry.x, geometry.y, width, height,
                "contains", contains)
            if (contains) {
                return win.windowId
            }
        }
        return ""
    }

    function moveMainEditorTabBefore(tabId, beforeTabId) {
        if (!tabId || tabId === "" || !beforeTabId || beforeTabId === "" || tabId === beforeTabId) return false

        const mainResult = root.removeEditorTabFromList(root.editorTabs || [], tabId)
        if (mainResult.tab) {
            root.editorTabs = root.insertTabBefore(mainResult.remaining, mainResult.tab, beforeTabId)
            return true
        }

        const poppedResult = root.removePoppedEditorTab(tabId)
        if (!poppedResult.tab) return false
        root.editorTabs = root.insertTabBefore(root.editorTabs || [], poppedResult.tab, beforeTabId)
        root.activeEditorTabId = poppedResult.tab.tabId
        return root.setCurrentPageFromEditorTab(poppedResult.tab)
    }

    function moveMainEditorTabToIndex(tabId, insertIndex) {
        if (!tabId || tabId === "") return false

        const mainResult = root.removeEditorTabFromList(root.editorTabs || [], tabId)
        if (!mainResult.tab) return false

        const fromIndex = root.indexOfEditorTab(root.editorTabs || [], tabId)
        const clampedIndex = Math.max(0, Math.min(mainResult.remaining.length, insertIndex))
        if (fromIndex === clampedIndex) return false

        root.editorTabs = root.insertTabAt(mainResult.remaining, mainResult.tab, clampedIndex)
        return true
    }

    function moveEditorTabToPoppedWindow(tabId, targetTabId) {
        if (!tabId || tabId === "" || !targetTabId || targetTabId === "" || tabId === targetTabId) return false

        if (root.indexOfEditorTab(root.editorTabs || [], tabId) >= 0
                && (root.workspaceChanging || !root.flushWorkspaceEdits())) return false
        const mainResult = root.removeEditorTabFromList(root.editorTabs || [], tabId)
        let draggedTab = mainResult.tab
        if (mainResult.tab) {
            root.editorTabs = mainResult.remaining
            if (root.activeEditorTabId === tabId) {
                const next = root.editorTabs.length > 0 ? root.editorTabs[Math.min(0, root.editorTabs.length - 1)] : null
                if (next) root.activateEditorTab(next.tabId)
                else root.activeEditorTabId = ""
            }
        } else {
            const removed = root.removePoppedEditorTab(tabId)
            draggedTab = removed.tab
        }
        if (!draggedTab) return false

        const windows = root.poppedEditorTabs || []
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (!win) continue
            const targetIndex = root.indexOfEditorTab(win.tabs || [], targetTabId)
            if (targetIndex < 0) continue
            root.updatePoppedEditorWindow(win.windowId, root.insertTabAt(win.tabs || [], draggedTab, targetIndex), draggedTab.tabId)
            root.activeSecondaryEditorWindowId = win.windowId
            root.debugUiLog("move tab to secondary window", root.tabLogTitle(draggedTab))
            return true
        }

        const newWindow = root.poppedEditorWindowForTab(draggedTab)
        root.poppedEditorTabs = (root.poppedEditorTabs || []).concat([newWindow])
        root.activeSecondaryEditorWindowId = newWindow.windowId
        root.debugUiLog("move tab to new secondary window", root.tabLogTitle(draggedTab))
        return true
    }

    function moveEditorTabToPoppedWindowById(tabId, targetWindowId) {
        if (!tabId || tabId === "" || !targetWindowId || targetWindowId === "") return false

        const target = root.poppedEditorWindowById(targetWindowId)
        if (!target) return false

        if (root.indexOfEditorTab(target.tabs || [], tabId) >= 0) {
            if (root.workspaceChanging || !root.flushWorkspaceEdits()) return false
            const currentTarget = root.poppedEditorWindowById(targetWindowId)
            const reordered = root.removeEditorTabFromList(currentTarget.tabs || [], tabId)
            root.updatePoppedEditorWindow(targetWindowId, reordered.remaining.concat([reordered.tab]), tabId)
            root.activeSecondaryEditorWindowId = targetWindowId
            return true
        }

        if (root.indexOfEditorTab(root.editorTabs || [], tabId) >= 0
                && (root.workspaceChanging || !root.flushWorkspaceEdits())) return false
        const mainResult = root.removeEditorTabFromList(root.editorTabs || [], tabId)
        let draggedTab = mainResult.tab
        if (mainResult.tab) {
            root.editorTabs = mainResult.remaining
            if (root.activeEditorTabId === tabId) {
                const next = root.editorTabs.length > 0 ? root.editorTabs[0] : null
                if (next) root.activateEditorTab(next.tabId)
                else root.activeEditorTabId = ""
            }
        } else {
            const removed = root.removePoppedEditorTab(tabId)
            draggedTab = removed.tab
        }
        if (!draggedTab) return false

        const currentTarget = root.poppedEditorWindowById(targetWindowId)
        root.updatePoppedEditorWindow(targetWindowId, (currentTarget.tabs || []).concat([draggedTab]), draggedTab.tabId)
        root.activeSecondaryEditorWindowId = targetWindowId
        root.debugUiLog("move tab to secondary window", root.tabLogTitle(draggedTab))
        return true
    }

    function refreshEditorTabsFromStorage() {
        function refreshList(source) {
            const out = []
            for (let i = 0; i < source.length; i++) {
                const tab = source[i]
                if (!tab || !tab.pageId) continue
                const page = root.pageById(tab.pageId)
                if (!page || (page.isIncomingSharedPage && page.shareState === "revoked")) continue
                out.push({
                    tabId: tab.tabId,
                    pageId: tab.pageId,
                    title: page.title || Placeholders.untitledPage,
                    icon: page.icon || "📄",
                    createdAt: page.createdAt || "",
                    updatedAt: page.updatedAt || ""
                })
            }
            return out
        }
        root.editorTabs = refreshList(root.editorTabs || [])
        const refreshedWindows = []
        const windows = root.poppedEditorTabs || []
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (!win) continue
            const tabs = refreshList(win.tabs || [])
            if (tabs.length === 0) continue
            refreshedWindows.push({
                windowId: win.windowId,
                activeTabId: root.indexOfEditorTab(tabs, win.activeTabId) >= 0 ? win.activeTabId : tabs[0].tabId,
                windowWidth: win.windowWidth || 900,
                windowHeight: win.windowHeight || 640,
                windowX: win.windowX,
                windowY: win.windowY,
                tabs: tabs
            })
        }
        root.poppedEditorTabs = refreshedWindows
    }

    function serializableEditorTabs(source) {
        const out = []
        const tabs = source || []
        for (let i = 0; i < tabs.length; i++) {
            const tab = tabs[i]
            if (!tab || !tab.pageId) continue
            out.push({
                pageId: tab.pageId,
                active: tab.tabId === root.activeEditorTabId
            })
        }
        return out
    }

    function persistEditorTabLayout() {
        if (!GeneralPreferences.saveEditorTabLayoutOnClose) {
            DataStore.setEditorTabLayout("")
            return
        }
        const layout = {
            main: root.serializableEditorTabs(root.editorTabs || []),
            popped: root.serializablePoppedEditorWindows(root.poppedEditorTabs || [])
        }
        DataStore.setEditorTabLayout(JSON.stringify(layout))
    }

    function persistShutdownUiState(reason) {
        // While other main windows stay open, the last one to close saves the layout.
        if (WindowManager.windowCount > 1) return
        if (root.debugWindowGeometry) console.log("WINDOW_GEOMETRY: flush settings reason=", reason)
        root.persistPageTreeSidebarWidth()
        root.persistWindowGeometry()
        root.persistEditorTabLayout()
    }

    function serializablePoppedEditorWindows(source) {
        const out = []
        const windows = source || []
        for (let i = 0; i < windows.length; i++) {
            const win = root.normalizedPoppedEditorWindow(windows[i])
            if (!win) continue
            out.push({
                activeTabId: win.activeTabId || "",
                windowWidth: win.windowWidth || 900,
                windowHeight: win.windowHeight || 640,
                tabs: root.serializableEditorTabs(win.tabs || [])
            })
        }
        return out
    }

    function tabFromSavedLayoutEntry(entry) {
        if (!entry || !entry.pageId) return null
        const page = root.pageById(entry.pageId)
        return page ? root.editorTabForPage(page, entry.pageId) : null
    }

    function restoreEditorTabLayoutIfEnabled() {
        if (root.editorTabLayoutRestored) return false
        root.editorTabLayoutRestored = true
        // A New Window starts on one page; the saved layout belongs to the hosting window.
        if (!root.hostsAppServices) return false
        if (!GeneralPreferences.saveEditorTabLayoutOnClose) return false
        const raw = DataStore.editorTabLayout()
        if (!raw || raw === "") return false
        let parsed = null
        try {
            parsed = JSON.parse(raw)
        } catch (e) {
            return false
        }
        const restoredMain = []
        const restoredPopped = []
        let activeTabId = ""
        const main = parsed.main || []
        for (let i = 0; i < main.length; i++) {
            const tab = root.tabFromSavedLayoutEntry(main[i])
            if (!tab) continue
            restoredMain.push(tab)
            if (main[i].active) activeTabId = tab.tabId
        }
        const popped = parsed.popped || []
        for (let j = 0; j < popped.length; j++) {
            const entry = popped[j]
            if (entry && entry.tabs) {
                const windowTabs = []
                let activePoppedTabId = ""
                for (let k = 0; k < entry.tabs.length; k++) {
                    const tab = root.tabFromSavedLayoutEntry(entry.tabs[k])
                    if (!tab) continue
                    windowTabs.push(tab)
                    if (entry.tabs[k].active || entry.activeTabId === entry.tabs[k].tabId) {
                        activePoppedTabId = tab.tabId
                    }
                }
                if (windowTabs.length > 0) {
                    restoredPopped.push({
                        windowId: "popped-restored-" + j + "-" + Date.now(),
                        activeTabId: activePoppedTabId || windowTabs[0].tabId,
                        windowWidth: entry.windowWidth || 900,
                        windowHeight: entry.windowHeight || 640,
                        tabs: windowTabs
                    })
                }
            } else {
                const poppedTab = root.tabFromSavedLayoutEntry(entry)
                if (poppedTab) restoredPopped.push(root.poppedEditorWindowForTab(poppedTab))
            }
        }
        if (restoredMain.length === 0 && restoredPopped.length === 0) return false
        root.editorTabs = restoredMain
        root.poppedEditorTabs = restoredPopped
        if (restoredMain.length > 0) {
            const tabToActivate = activeTabId !== ""
                ? restoredMain.find(function(tab) { return tab.tabId === activeTabId })
                : restoredMain[0]
            if (tabToActivate) {
                root.activeEditorTabId = tabToActivate.tabId
                root.setCurrentPageFromEditorTab(tabToActivate)
            }
        }
        root.restoredEditorTabsReady = true
        return true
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

    function editorTabHistory(tabId) {
        const histories = root.editorTabHistoryById || ({})
        const history = tabId && tabId !== "" ? histories[tabId] : null
        return {
            back: history && history.back ? history.back : [],
            forward: history && history.forward ? history.forward : []
        }
    }

    function updateEditorTabHistory(tabId, back, forward) {
        if (!tabId || tabId === "") return
        const histories = Object.assign({}, root.editorTabHistoryById || {})
        histories[tabId] = {
            back: (back || []).slice(),
            forward: (forward || []).slice()
        }
        root.editorTabHistoryById = histories
    }

    function activeEditorTabHistory() {
        return root.editorTabHistory(root.activeEditorTabId)
    }

    function updateActiveEditorTabHistory(back, forward) {
        root.updateEditorTabHistory(root.activeEditorTabId, back, forward)
    }

    function pruneViewHistoryStacks() {
        const histories = root.editorTabHistoryById || ({})
        const next = ({})
        const tabIds = Object.keys(histories)
        for (let i = 0; i < tabIds.length; i++) {
            const tabId = tabIds[i]
            const history = histories[tabId] || ({})
            next[tabId] = {
                back: root.sanitizedHistoryStack(history.back),
                forward: root.sanitizedHistoryStack(history.forward)
            }
        }
        root.editorTabHistoryById = next
    }

    function pushCurrentPageToBackHistoryFor(targetPageId) {
        const currentId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        if (!currentId || currentId === "" || currentId === targetPageId) return
        const history = root.activeEditorTabHistory()
        const withoutCurrent = history.back.filter(function(id) { return id !== currentId })
        root.updateActiveEditorTabHistory(root.trimHistoryStack(withoutCurrent.concat([currentId])), history.forward)
    }

    function canNavigateBackInHistory() {
        return root.activeEditorTabHistory().back.length > 0
    }

    function canNavigateForwardInHistory() {
        return root.activeEditorTabHistory().forward.length > 0
    }

    // Opens a zinc://page/ link, mapping an owner's page id to its local shared mirror.
    function openPageLink(targetPageId) {
        if (!targetPageId || targetPageId === "") return false
        const resolved = DataStore && DataStore.resolvePageLink
            ? DataStore.resolvePageLink(targetPageId)
            : ({ pageId: targetPageId, status: "ok" })
        if (resolved.status === "ok") {
            return root.navigateToPage(resolved.pageId, {
                recordHistory: true,
                syncSelection: true,
                openMobileEditor: false,
                focusTarget: "content"
            })
        }
        const fromSharedPage = !!root.currentPage && !!DataStore && !!DataStore.pageShareState &&
            !!DataStore.pageShareState(root.currentPage.id).isIncomingSharedPage
        pageLinkNotice.show(resolved.status === "revoked"
            ? qsTr("Your access to this page was revoked.")
            : (fromSharedPage ? qsTr("This page hasn't been shared with you.")
                              : qsTr("This linked page couldn't be found.")))
        return false
    }

    function navigateToPage(pageId, options) {
        const id = pageId || ""
        if (!id || id === "") return false
        // Workspace file references that are not editable Markdown open in their default application.
        if (DataStore && DataStore.isFilePageId(id) && !DataStore.getPage(id).pageId) return DataStore.openFileReference(id)
        const page = root.pageById(id)
        if (!page || (page.isIncomingSharedPage && page.shareState === "revoked")) return false

        const opts = options || ({})
        const recordHistory = !("recordHistory" in opts) || !!opts.recordHistory
        const shouldSyncSelection = !("syncSelection" in opts) || !!opts.syncSelection
        const shouldOpenMobileEditor = !("openMobileEditor" in opts) || !!opts.openMobileEditor

        if (recordHistory) {
            root.pushCurrentPageToBackHistoryFor(id)
            const history = root.activeEditorTabHistory()
            root.updateActiveEditorTabHistory(history.back, [])
        }

        if (DataStore && DataStore.setLastViewedPageId) {
            DataStore.setLastViewedPageId(id)
        }
        root.setActiveEditorTabPage(id)
        root.currentPage = root.currentPageFromPage(page, id)

        if (shouldSyncSelection) {
            if (pageTree) pageTree.selectedPageId = id
            if (typeof mobilePageTree !== "undefined" && mobilePageTree) mobilePageTree.selectedPageId = id
        }

        if (isMobile) {
            if (shouldOpenMobileEditor && mobileStack && mobileStack.depth === 1) {
                mobileStack.push(mobileEditorComponent)
            }
            root.loadCurrentPageInMobileEditor(id)
        } else {
            root.loadCurrentPageInActiveEditor(id)
        }
        if (opts.focusTarget) {
            scheduleLater(() => {
                if (root.currentPage && root.currentPage.id === id) root.focusActiveEditor(opts.focusTarget)
            })
        }
        return true
    }

    function replacementPageIdAfterShareRevocation(revokedPageId) {
        if (!DataStore || !DataStore.getAllPages) return ""
        const candidates = (DataStore.getAllPages() || []).filter(function(page) {
            return page && page.pageId && page.pageId !== revokedPageId &&
                !(page.isIncomingSharedPage && page.shareState === "revoked")
        })
        const localPages = candidates.filter(function(page) {
            return !page.isIncomingSharedPage
        })
        const replacement = localPages.length > 0 ? localPages[0]
                                                  : (candidates.length > 0 ? candidates[0] : null)
        return replacement ? replacement.pageId : ""
    }

    function handleIncomingSharedPageRevoked(pageId) {
        if (!pageId || pageId === "") return
        const wasCurrent = root.currentPage && root.currentPage.id === pageId
        console.log("SHAREUI: incoming page revoked localPageId=", pageId,
                    "wasCurrent=", !!wasCurrent)

        root.pruneViewHistoryStacks()
        root.refreshEditorTabsFromStorage()

        if (!wasCurrent) return

        const remainingTabs = root.editorTabs || []
        let replacementId = remainingTabs.length > 0 ? remainingTabs[0].pageId : ""
        if (replacementId === "") {
            replacementId = root.replacementPageIdAfterShareRevocation(pageId)
        }
        if (replacementId !== "") {
            console.log("SHAREUI: leaving revoked page localPageId=", pageId,
                        "replacementPageId=", replacementId)
            root.navigateToPage(replacementId, {
                recordHistory: false,
                syncSelection: true,
                openMobileEditor: false
            })
            return
        }

        root.currentPage = null
        root.activeEditorTabId = ""
        if (pageTree) pageTree.selectedPageId = ""
        if (typeof mobilePageTree !== "undefined" && mobilePageTree) {
            mobilePageTree.selectedPageId = ""
        }
        if (!isMobile) {
            if (blockEditor && blockEditor.clearPage) blockEditor.clearPage()
            if (markdownEditor && markdownEditor.clearPage) markdownEditor.clearPage()
        }
    }

    // Opens today's journal page, creating it (and its parent pages) on first use.
    function openTodayPage() {
        const pageId = DataStore && DataStore.ensureDailyPage
            ? DataStore.ensureDailyPage(Qt.formatDate(new Date(), "yyyy-MM-dd"))
            : ""
        if (!pageId) return false
        return root.navigateToPage(pageId, { focusTarget: "content" })
    }

    function navigateToParentPage() {
        if (!root.currentPage) return
        const page = root.pageById(root.currentPage.id)
        if (page && page.parentId) root.navigateToPage(page.parentId, { focusTarget: "content" })
    }

    function navigateBackInHistory() {
        if (!root.canNavigateBackInHistory()) return
        const history = root.activeEditorTabHistory()
        const source = history.back
        const targetId = source[source.length - 1] || ""
        if (!targetId || targetId === "") return
        const currentId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        let forward = history.forward
        if (currentId && currentId !== "") {
            const withoutCurrent = forward.filter(function(id) { return id !== currentId })
            forward = root.trimHistoryStack(withoutCurrent.concat([currentId]))
        }
        root.updateActiveEditorTabHistory(source.slice(0, source.length - 1), forward)
        if (!root.navigateToPage(targetId, { recordHistory: false })) {
            root.pruneViewHistoryStacks()
        }
    }

    function navigateForwardInHistory() {
        if (!root.canNavigateForwardInHistory()) return
        const history = root.activeEditorTabHistory()
        const source = history.forward
        const targetId = source[source.length - 1] || ""
        if (!targetId || targetId === "") return
        const currentId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        let back = history.back
        if (currentId && currentId !== "") {
            const withoutCurrent = back.filter(function(id) { return id !== currentId })
            back = root.trimHistoryStack(withoutCurrent.concat([currentId]))
        }
        root.updateActiveEditorTabHistory(back, source.slice(0, source.length - 1))
        if (!root.navigateToPage(targetId, { recordHistory: false })) {
            root.pruneViewHistoryStacks()
        }
    }

    function openCurrentMobileEditorPage() {
        const id = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        if (!id || id === "") return false
        return root.navigateToPage(id, {
            recordHistory: false,
            syncSelection: true,
            openMobileEditor: true
        })
    }

    function resolveHistoryReplacementAfterRemoval(removedPageId) {
        root.pruneViewHistoryStacks()
        const removedId = removedPageId || ""
        const history = root.activeEditorTabHistory()
        const back = history.back.filter(function(id) { return id !== removedId })
        const forward = history.forward.filter(function(id) { return id !== removedId })
        root.updateActiveEditorTabHistory(back, forward)
        if (back.length > 0) {
            const targetId = back[back.length - 1] || ""
            root.updateActiveEditorTabHistory(back.slice(0, back.length - 1), forward)
            if (targetId && targetId !== "") {
                return root.pageById(targetId)
            }
        }
        return null
    }

    function applyStartupPageDesktop() {
        if (root.workspaceChanging) return
        if (startupPageAppliedDesktop || isMobile) return
        const pages = pageTree ? pageTree.getAllPages() : []
        if (!pages || pages.length === 0) return
        startupPageAppliedDesktop = true
        if (root.restoreEditorTabLayoutIfEnabled()) return
        const opened = root.initialPageId !== "" && root.pageById(root.initialPageId) ? root.initialPageId : ""
        const startupId = opened || (DataStore ? DataStore.resolveStartupPageId(pages) : "")
        if (DataStore && DataStore.resolveStartupCursorHint) {
            root.pendingStartupCursorHint = DataStore.resolveStartupCursorHint(startupId)
        }
        if (pageTree) {
            pageTree.ensureInitialPage(startupId)
        }
    }

    function applyStartupPageMobile() {
        if (root.workspaceChanging) return
        if (startupPageAppliedMobile || !isMobile) return
        if (!DataStore) return
        const pages = DataStore.getAllPages()
        if (!pages || pages.length === 0) return
        const startupId = DataStore.resolveStartupPageId(pages)
        if (!startupId || startupId === "") return
        root.mobilePageTreeRevealPending = true
        if (root.restoreEditorTabLayoutIfEnabled()) {
            startupPageAppliedMobile = true
            return
        }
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

    function revealCurrentPageInMobileTreeIfPending() {
        if (!root.mobilePageTreeRevealPending || !isMobile) return
        if (!mobileStack || mobileStack.depth !== 1 || mobileStack.busy) return
        const tree = root.mobilePageTreeItem
        const pageId = root.currentPage && root.currentPage.id ? root.currentPage.id : ""
        if (!tree || pageId === "") return
        root.mobilePageTreeRevealPending = false
        tree.revealPage(pageId)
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

        function onPagesMovedToTrashBySync(count, deviceName) {
            if (!root.hostsAppServices) return
            pageLinkNotice.show(deviceName
                ? qsTr("%n page(s) moved to Trash by %1", "", count).arg(deviceName)
                : qsTr("%n page(s) moved to Trash by a paired device", "", count))
        }

        function onDatabasePathChanged() {
            root.resetSyncSessionState()
        }

        function onError(message) { root.workspaceError = message }

        function onSchemaVersionChanged() {
            root.resetSyncSessionState()
        }

        function onPagesChanged() {
            if (root.workspaceChanging) return
            const t0 = root.debugSyncUi ? Date.now() : 0
            root.pruneViewHistoryStacks()
            root.refreshEditorTabsFromStorage()
            root.refreshFullWidthPages()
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

        function onIncomingSharedPageRevoked(pageId) {
            root.handleIncomingSharedPageRevoked(pageId)
        }

        function onPageConflictDetected(conflict) {
            if (root.hostsAppServices) root.showSyncConflict(conflict)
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

    // Peer requests and discovery updates are handled once, by the hosting window.
    Connections {
        target: appSyncController
        enabled: root.hostsAppServices

        function onPeerDiscovered(deviceId, deviceName, host, port) {
            if (!DataStore) return
            if (!deviceId) return
            if (deviceName && deviceName !== "") {
                DataStore.setPairedDeviceName(deviceId, deviceName)
            }
            if (host && host !== "" && port && port > 0) {
                DataStore.updatePairedDeviceEndpoint(deviceId, host, port)
            }
        }

        function onPairingRequestReceived(deviceId, deviceName, host, port, userName) {
            console.log("SYNCUI: pairingRequestReceived", deviceId, deviceName, host, port, userName)
            if (pairingDialog && pairingDialog.visible) {
                console.log("SYNCUI: pairingRequestReceived suppressed while pairing dialog is active")
                return
            }
            if (isRepairRejected(deviceId)) {
                if (appSyncController && deviceId && appSyncController.sendPairingResponse) {
                    appSyncController.sendPairingResponse(deviceId, false, "Repair was rejected on this device") // reason sent to the peer; not translated (L2.1)
                }
                return
            }
            incomingHostnamePairDialog.deviceId = deviceId || ""
            incomingHostnamePairDialog.deviceName = deviceName || "Unknown device" // stored sentinel, shown with Placeholders.deviceName
            incomingHostnamePairDialog.userName = root.peerUserName(deviceId, userName)
            incomingHostnamePairDialog.host = host || ""
            incomingHostnamePairDialog.port = port || 0
            incomingHostnamePairDialog.open()
        }

        function onDirectShareRequestReceived(deviceId, deviceName, userName,
                                              host, port, shareChannelId) {
            console.log("SYNCUI: directShareRequestReceived",
                        deviceId, deviceName, userName, host, port)
            if (!deviceId || deviceId === "" || !shareChannelId || shareChannelId === "") return
            if (DataStore && DataStore.isDeviceUnpaired(deviceId)) {
                appSyncController.respondToDirectShare(
                    deviceId, shareChannelId, DataStore.currentUserName(),
                    false, true, "This user is blocked") // reason sent to the peer; not translated (L2.1)
                return
            }
            incomingDirectShareDialog.deviceId = deviceId
            incomingDirectShareDialog.deviceName = deviceName || "Unknown device" // stored sentinel, shown with Placeholders.deviceName
            incomingDirectShareDialog.userName = userName || ""
            incomingDirectShareDialog.host = host || ""
            incomingDirectShareDialog.port = port || 0
            incomingDirectShareDialog.shareChannelId = shareChannelId
            incomingDirectShareDialog.open()
        }

        function onPeerHelloReceived(deviceId, deviceName, host, port) {
            console.log("SYNCUI: peerHelloReceived", deviceId, deviceName, host, port)
            if (DataStore && deviceId && deviceId !== "" && deviceName && deviceName !== "") {
                DataStore.setPairedDeviceName(deviceId, deviceName)
            }
            if (DataStore && deviceId && deviceId !== "" && host && host !== "" && port && port > 0) {
                DataStore.updatePairedDeviceEndpoint(deviceId, host, port)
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
            repairRequiredDialog.titleText = qsTr("Re-pair Required")
            repairRequiredDialog.canRemovePairing = true
            repairRequiredDialog.clearVersionMismatchContext()
            //: %1 and %2 are device IDs, %3:%4 the host and port
            repairRequiredDialog.details = qsTr("This paired device was reset/reinstalled.\n\n"
                                                + "Expected deviceId: %1\n"
                                                + "Actual deviceId: %2\n"
                                                + "Endpoint: %3:%4\n\n"
                                                + "Remove the old pairing and pair again.")
                .arg(expectedDeviceId).arg(actualDeviceId || root.unknownValueLabel())
                .arg(host || root.unknownValueLabel()).arg(port || 0)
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
            repairRequiredDialog.titleText = qsTr("Sync Blocked")
            repairRequiredDialog.canRemovePairing = false
            repairRequiredDialog.clearVersionMismatchContext()
            //: %1 is the peer (device ID and name), %2 and %3 schema version numbers, %4:%5 the host and port
            repairRequiredDialog.details = qsTr("Sync was blocked because the database schema versions do not match.\n\n"
                                                + "Peer: %1\n"
                                                + "Peer schema: v%2\n"
                                                + "This schema: v%3\n"
                                                + "Endpoint: %4:%5\n\n"
                                                + "Update both devices to compatible Zinc versions before syncing.")
                .arg(root.peerLabel(deviceId, deviceName)).arg(remoteDbSchemaVersion).arg(localDbSchemaVersion)
                .arg(host || root.unknownValueLabel()).arg(port || 0)
            repairRequiredDialog.open()
        }

        function onPairingRemovedByPeer(deviceId, deviceName) {
            console.log("SYNCUI: pairingRemovedByPeer", deviceId, deviceName)
            if (!deviceId || deviceId === "") return
            repairRequiredDialog.pairedDeviceId = ""
            repairRequiredDialog.titleText = qsTr("Pairing Removed")
            repairRequiredDialog.canRemovePairing = false
            repairRequiredDialog.clearVersionMismatchContext()
            //: %1 is the other device (ID and name)
            repairRequiredDialog.details = qsTr("%1 removed its pairing with this device, so sync with it has stopped.\n\n"
                                                + "To sync again, remove this device from Blocked Devices in that device's "
                                                + "Settings → Sync & Sharing, then pair the devices again.")
                .arg(root.peerLabel(deviceId, deviceName))
            repairRequiredDialog.open()
        }

        function onPeerClientVersionIncompatible(deviceId, remoteClientVersion, localClientVersion, deviceName, host, port) {
            console.log("SYNCUI: peerClientVersionIncompatible", deviceId, remoteClientVersion, localClientVersion, deviceName, host, port)
            if (!deviceId || deviceId === "") return
            blockedReconnectUntilByDeviceId[deviceId] = Date.now() + 60000
            if (SyncPreferences.isClientVersionMismatchDismissed(deviceId, localClientVersion, remoteClientVersion)) return

            const promptKey = "client-version:" + deviceId
            const promptedUntil = repairPromptedUntilByDeviceId[promptKey]
            if (promptedUntil && Date.now() < promptedUntil) return
            repairPromptedUntilByDeviceId[promptKey] = Date.now() + 60000

            repairRequiredDialog.pairedDeviceId = ""
            repairRequiredDialog.titleText = qsTr("Sync Blocked")
            repairRequiredDialog.canRemovePairing = false
            repairRequiredDialog.canDismissForVersion = true
            repairRequiredDialog.mismatchDeviceId = deviceId
            repairRequiredDialog.mismatchLocalVersion = localClientVersion || ""
            repairRequiredDialog.mismatchRemoteVersion = remoteClientVersion || ""
            //: %1 is the peer (device ID and name), %2 and %3 app versions, %4:%5 the host and port
            repairRequiredDialog.details = qsTr("Sync was blocked because the devices are running different major versions of Zinc.\n\n"
                                                + "Peer: %1\n"
                                                + "Peer version: %2\n"
                                                + "This version: %3\n"
                                                + "Endpoint: %4:%5\n\n"
                                                + "Update both devices to the same major version of Zinc before syncing.")
                .arg(root.peerLabel(deviceId, deviceName)).arg(remoteClientVersion || root.unknownValueLabel())
                .arg(localClientVersion || root.unknownValueLabel()).arg(host || root.unknownValueLabel()).arg(port || 0)
            repairRequiredDialog.open()
        }

        function onPeerClientVersionMismatch(deviceId, remoteClientVersion, localClientVersion, deviceName, host, port) {
            console.log("SYNCUI: peerClientVersionMismatch", deviceId, remoteClientVersion, localClientVersion, deviceName, host, port)
            if (!deviceId || deviceId === "") return
            if (SyncPreferences.isClientVersionMismatchDismissed(deviceId, localClientVersion, remoteClientVersion)) return
            const promptKey = "client-version:" + deviceId
            const promptedUntil = repairPromptedUntilByDeviceId[promptKey]
            if (promptedUntil && Date.now() < promptedUntil) return
            repairPromptedUntilByDeviceId[promptKey] = Date.now() + 60000

            repairRequiredDialog.pairedDeviceId = ""
            repairRequiredDialog.titleText = qsTr("Sync Warning")
            repairRequiredDialog.canRemovePairing = false
            repairRequiredDialog.canDismissForVersion = true
            repairRequiredDialog.mismatchDeviceId = deviceId
            repairRequiredDialog.mismatchLocalVersion = localClientVersion || ""
            repairRequiredDialog.mismatchRemoteVersion = remoteClientVersion || ""
            //: %1 is the peer (device ID and name), %2 and %3 app versions, %4:%5 the host and port
            repairRequiredDialog.details = qsTr("The connected devices are running different Zinc versions. Sync will continue, but behavior may differ.\n\n"
                                                + "Peer: %1\n"
                                                + "Peer version: %2\n"
                                                + "This version: %3\n"
                                                + "Endpoint: %4:%5")
                .arg(root.peerLabel(deviceId, deviceName)).arg(remoteClientVersion || root.unknownValueLabel())
                .arg(localClientVersion || root.unknownValueLabel()).arg(host || root.unknownValueLabel()).arg(port || 0)
            repairRequiredDialog.open()
        }

        function onPeerApprovalRequired(deviceId, deviceName, host, port, userName) {
            console.log("SYNCUI: peerApprovalRequired", deviceId, deviceName, host, port, userName)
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
            incomingPairDialog.deviceName = deviceName || "Unknown device" // stored sentinel, shown with Placeholders.deviceName
            incomingPairDialog.userName = root.peerUserName(id, userName)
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
        if (root.workspaceChanging || !root.databaseActive) return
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
        enabled: appSyncController !== null && root.hostsAppServices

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
        if (!root.hostsAppServices) return
        if (root.workspaceChanging) return
        if (!root.databaseActive) return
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

        // Pairing in another window also holds the shared session.
        if (appSyncController.pairingFlowActive) return

        // Always configured: a device without saved sync settings gets them now.
        if (appSyncController.tryAutoStart("Zinc Device")) {
            console.log("SYNC: auto-started from settings")
        }
    }

    // Opportunistic direct reconnect to paired endpoints (useful when discovery is slow/unavailable).
    Timer {
        id: syncReconnectTimer
        interval: 5000
        repeat: true
        running: !root.syncDisabled && root.hostsAppServices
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
                if (appSyncController.isPeerConnected && appSyncController.isPeerConnected(d.deviceId)) continue
                var blockedUntil = blockedReconnectUntilByDeviceId[d.deviceId]
                if (blockedUntil && Date.now() < blockedUntil) continue
                if (blockedUntil && Date.now() >= blockedUntil) delete blockedReconnectUntilByDeviceId[d.deviceId]
                appSyncController.connectToPeer(d.deviceId, d.host, d.port)
            }
        }
    }

    Connections {
        target: Qt.application
        function onStateChanged() {
            if (!root.isMobile) return
            if (Qt.application.state === Qt.ApplicationSuspended
                    || Qt.application.state === Qt.ApplicationHidden
                    || Qt.application.state === Qt.ApplicationInactive) {
                if (!root.flushWorkspaceEdits()) return
                root.persistShutdownUiState("application-state-" + Qt.application.state)
            }
        }
    }
    
    // On Android an unhandled back press closes the window, so a close here is the back button.
    readonly property bool hardwareBackClosesApp: PlatformInfo.os === "android"
    // Set when the user confirms in closeAppConfirmDialog, so the close it starts goes through.
    property bool mobileCloseConfirmed: false

    CloseAppConfirmDialog {
        id: closeAppConfirmDialog
        objectName: "closeAppConfirmDialog"

        onAnswered: function(closeApp, remember) {
            GeneralPreferences.mobileBackAtPageTree = MobileBack.modeAfterAnswer(GeneralPreferences.mobileBackAtPageTree, closeApp, remember)
            if (!closeApp) return
            root.mobileCloseConfirmed = true
            root.close()
        }
    }

    // Handle Android back button
    onClosing: function(close) {
        if (root.workspaceChanging || !root.flushWorkspaceEdits()) {
            close.accepted = false
            return
        }
        if (isMobile && mobileStack && mobileStack.depth > 1) {
            root.persistShutdownUiState("mobile-close-pop-editor")
            close.accepted = false
            mobileStack.pop()
            return
        }
        if (root.hardwareBackClosesApp) {
            const action = MobileBack.rootBackAction(GeneralPreferences.mobileBackAtPageTree, root.mobileCloseConfirmed)
            if (action !== "close") {
                close.accepted = false
                if (action === "ask" && !closeAppConfirmDialog.visible) closeAppConfirmDialog.open()
                return
            }
        }
        root.persistShutdownUiState("closing")
    }
}
