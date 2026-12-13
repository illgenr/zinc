import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQml.Models
import zinc
import "Placeholders.js" as Placeholders

Item {
    id: root


    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    readonly property bool databaseActive: DataStore && DataStore.schemaVersion >= 0
    enabled: databaseActive
    
    property bool collapsed: false
    property bool showNewPageButton: true
    property bool showNewNotebookButton: true
    property bool showSortButton: true
    property bool showExpandArrowsAlways: false
    property bool actionsAlwaysVisible: false
    property bool activateOnSingleTap: true
    property int actionButtonSize: 20
    property bool deferStorageReloads: false
    property string selectedPageId: ""
    property var selectedNodeKeys: []
    property string sortMode: "alphabetical" // "alphabetical" | "updatedAt" | "createdAt"
    property bool enableContextMenu: true
    property var remoteCursors: []
    property int remoteCursorsRevision: 0
    // Tracks only the set of page IDs that have at least one remote cursor.
    // Updated separately from remoteCursorsRevision so title bindings only re-evaluate
    // when a cursor moves to a different page — not on every cursor-position tick.
    property var _cursorPageSet: ({})
    property int _cursorPageSetRevision: 0
    property string expansionStateScope: ""
    property string templatesNotebookName: "Templates"
    property string titleDisplayMode: GeneralPreferences.pageTreeTitleDisplayMode
    property string leftClickFocusBehavior: GeneralPreferences.pageTreeLeftClickFocusBehavior
    property bool debugUi: Qt.application.arguments.indexOf("--debug-ui") !== -1
    property bool debugSyncUi: Qt.application.arguments.indexOf("--debug-sync-ui") !== -1
        || (typeof debugSyncUiEnabled !== "undefined" && debugSyncUiEnabled)
    property bool typeaheadSearchCollapsed: GeneralPreferences.pageTreeTypeaheadSearchCollapsed
    property bool typeaheadCaseSensitive: GeneralPreferences.pageTreeTypeaheadCaseSensitive
    property int typeaheadTimeoutMs: GeneralPreferences.pageTreeTypeaheadTimeoutMs
    // Order digit runs in titles by value ("9" before "42") instead of character by character.
    property bool numericTitleSort: GeneralPreferences.pageTreeNumericTitleSort
    property bool sharedPagesFirst: GeneralPreferences.pageTreeSharedPagesFirst
    // Show only incoming shared pages; local pages, notebooks and files are hidden, not removed.
    property bool sharedOnly: false

    onRemoteCursorsChanged: {
        remoteCursorsRevision++
        // Rebuild the page-set and only bump its revision when the set actually changes.
        // This prevents O(N_pages) title binding re-evaluation on every cursor-position tick.
        const newSet = {}
        const cursors = remoteCursors || []
        for (let i = 0; i < cursors.length; i++) {
            const c = cursors[i] || {}
            if (c.pageId) newSet[c.pageId] = true
        }
        const oldKeys = Object.keys(root._cursorPageSet).sort().join(",")
        const newKeys = Object.keys(newSet).sort().join(",")
        if (oldKeys !== newKeys) {
            root._cursorPageSet = newSet
            root._cursorPageSetRevision++
        }
    }
    
    signal pageSelected(string pageId, string title)
    signal createdPageSelected(string pageId)
    signal pagesChanged()
    signal pageActivatedByKeyboard(string pageId, string title)
    signal editorFocusRequested()
    signal newNotebookRequested()
    signal openPageInNewTabRequested(string pageId)
    signal sharePageRequested(string pageId, string title)
    signal shareNotebookRequested(string notebookId, string title)
    signal sharedWithPageRequested(string pageId, string title)
    signal sharedWithNotebookRequested(string notebookId, string title)

    property bool _dragActive: false
    property real _dragY: 0
    property real _dragHotSpotX: 0
    property real _dragHotSpotY: 0
    property string _draggedPageId: ""
    // Latest drag pointer, in scene coordinates and mapped into this item for the overlay chip.
    property real _dragSceneX: 0
    property real _dragSceneY: 0
    property real _dragPointerX: 0
    property real _dragPointerY: 0
    // Snapshot of the lifted row shown by the overlay chip while a page drag is active.
    property var _dragChip: ({ icon: "", title: "", titleWidth: 0, width: 0, height: 0, iconPixelSize: 0, titlePixelSize: 0 })
    // Set once the list scrolls far mid-drag so the dragged row's delegate (which owns the pointer grab)
    // is not recycled when it leaves the cache buffer.
    property bool _dragKeepRowsAlive: false
    property real _dragStartContentY: 0
    // Edge auto-scroll while dragging a page: the band near each list edge where scrolling kicks in,
    // the top speed reached at (and past) the edge, and the current smoothed velocity.
    readonly property real _autoScrollZone: Math.max(36, Math.min(72, (pageList ? pageList.height : 0) * 0.2))
    readonly property real _autoScrollMaxSpeed: 1600
    property real _autoScrollVelocity: 0
    property string _dragSource: ""
    property int _dragPlaceholderIndex: -1
    property real _dragLastPlaceholderUpdateAtMs: 0
    readonly property int _desktopDragPlaceholderIntervalMs: 16
    property int _dragProfileSlowFrameMs: 24
    property int _dragProfileSlowLookupMs: 4
    property bool _dragProfileActive: false
    property string _dragProfileSource: ""
    property string _dragProfilePageId: ""
    property real _dragProfileStartedAtMs: 0
    property real _dragProfileLastMoveAtMs: 0
    property int _dragProfileMoveCount: 0
    property int _dragProfileSkippedMoveCount: 0
    property int _dragProfileSlowMoveCount: 0
    property int _dragProfilePlaceholderChanges: 0
    property real _dragProfileTotalLookupMs: 0
    property real _dragProfileMaxLookupMs: 0
    property real _dragProfileMaxFrameGapMs: 0
    property var _pendingDragVerification: null
    property bool _componentReady: false
    readonly property bool _isMobile: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
    readonly property int _inlineRowHeight: root._isMobile ? 44 : 36
    readonly property int _treeIndentWidth: 12
    readonly property int _treeIconSlotWidth: 18
    // Bumped when share peers send new profiles so shared-user rows re-read their avatar.
    property int _sharedUserProfileRevision: 0
    // Mobile action buttons keep their full-height touch target but sit closer together.
    readonly property int _actionButtonWidth: _isMobile ? Math.round(actionButtonSize * 0.75) : actionButtonSize
    readonly property int _actionButtonSpacing: _isMobile ? 0 : 2
    // Desktop adds child pages via the context menu / shortcuts; mobile keeps the inline button.
    readonly property bool _showAddChildButton: root._isMobile

    property string _inlineMode: "" // "" | "newNotebook" | "rename"
    property string _inlineKind: "" // "page" | "notebook"
    property string _inlinePageId: ""
    property string _inlineNotebookId: ""
    property string _inlineText: ""
    property var _activeRenameField: null

    property string _pendingDeleteNotebookId: ""
    property string _pendingDeleteNotebookTitle: ""
    property var _copiedTreeNode: null
    property var _movingTreeNode: null
    property string _pendingTemplateParentPageId: ""
    readonly property bool interactionPopupVisible: typeaheadPopup.visible || sortMenu.visible
        || (pageContextMenuLoader.item !== null && pageContextMenuLoader.item.visible)
        || fileContextMenu.visible
    // WorkspaceFilesPane that owns file pickers, confirmations and status for workspace file rows.
    property var filesController: null
    readonly property int workspaceFileRowLimit: 2000

    property string _typeaheadBuffer: ""
    property string _typeaheadLastSingleChar: ""
    property bool _typeaheadPinnedByArrow: false
    property string _lastTreeSnapshotKey: ""
    property real _pendingViewportContentY: -1
    property var _pendingViewportSnapshot: null
    property int _pendingViewportRestoreAttempt: 0
    property real _lastStableContentHeight: 0
    property real _lastStableContentY: 0
    property bool _viewportClampScheduled: false
    property bool _viewportGuardActive: false
    property string _lastViewportLogKey: ""
    property real _lastLoggedContentHeight: -1
    property int _lastLoggedVisibleRowCount: -1
    property int _selectionAnchorIndex: -1
    property int _suppressNextStoragePageReloads: 0
    property bool _storageReloadDeferred: false
    property bool _pagesChangedEmitting: false
    property bool _pagesChangedPending: false
    property var _persistedExpandedStateByNodeKey: ({})
    onSortModeChanged: {
        if (!root._componentReady) return
        logUiSortState("sortModeChanged:beforeLoad")
        root._lastTreeSnapshotKey = ""
        loadPagesFromStorage()
        pagesChanged()
        logUiSortState("sortModeChanged:afterEmit")
    }
    onSelectedPageIdChanged: {
        if (!debugSyncUi) return
        debugLogPageTreeStructure("selectedPageChanged", {
            selectedPageId: root.selectedPageId || "",
            contentY: pageList ? pageList.contentY : -1,
            contentHeight: pageList ? pageList.contentHeight : -1
        })
    }
    onExpansionStateScopeChanged: {
        if (!root._componentReady) return
        root._persistedExpandedStateByNodeKey = loadPersistedExpandedState()
        root._lastTreeSnapshotKey = ""
        loadPagesFromStorage()
        pagesChanged()
    }
    onVisibleChanged: {
        logUiSortState("rootVisibleChanged")
        maybeFlushDeferredStorageReload()
    }
    onEnabledChanged: logUiSortState("rootEnabledChanged")
    onDatabaseActiveChanged: logUiSortState("databaseActiveChanged")
    onWidthChanged: maybeFlushDeferredStorageReload()
    onHeightChanged: maybeFlushDeferredStorageReload()
    onDeferStorageReloadsChanged: maybeFlushDeferredStorageReload()

    function beginNewNotebook() {
        if (!root.databaseActive) return
        root._inlineMode = "newNotebook"
        root._inlineKind = "notebook"
        root._inlinePageId = ""
        root._inlineNotebookId = ""
        root._inlineText = ""
        scheduleLater(() => {
            if (newNotebookField) newNotebookField.forceActiveFocus()
        })
    }

    function beginRenamePage(pageId, title) {
        if (!pageId || pageId === "" || isFilePageId(pageId) || isBuiltInPageId(pageId)) return
        root._inlineMode = "rename"
        root._inlineKind = "page"
        root._inlinePageId = pageId
        root._inlineNotebookId = ""
        root._inlineText = Placeholders.editablePageTitle(title)
        scheduleLater(() => {
            if (root._activeRenameField) {
                root._activeRenameField.forceActiveFocus()
                root._activeRenameField.selectAll()
            }
        })
    }

    function beginRenameNotebook(notebookId, title) {
        if (!notebookId || notebookId === "") return
        root._inlineMode = "rename"
        root._inlineKind = "notebook"
        root._inlinePageId = ""
        root._inlineNotebookId = notebookId
        root._inlineText = Placeholders.editableNotebookName(title)
        scheduleLater(() => {
            if (root._activeRenameField) {
                root._activeRenameField.forceActiveFocus()
                root._activeRenameField.selectAll()
            }
        })
    }

    function cancelInlineEdit() {
        root._inlineMode = ""
        root._inlineKind = ""
        root._inlinePageId = ""
        root._inlineNotebookId = ""
        root._inlineText = ""
        root._activeRenameField = null
    }

    function commitInlineEdit() {
        if (!root.databaseActive) {
            cancelInlineEdit()
            return true
        }
        const text = (root._inlineText || "").trim()
        if (root._inlineMode === "newNotebook") {
            if (!text) {
                cancelInlineEdit()
                return true
            }
            if (DataStore && DataStore.createNotebook) {
                if (!DataStore.createNotebook(text)) return false
            }
            cancelInlineEdit()
            loadPagesFromStorage()
            emitPagesChangedSafe()
            return true
        }
        if (root._inlineMode === "rename" && root._inlineKind === "page") {
            if (!root._inlinePageId || root._inlinePageId === "") {
                cancelInlineEdit()
                return true
            }
            if (text) {
                if (!updatePageTitle(root._inlinePageId, text)) return false
            }
            cancelInlineEdit()
            return true
        }
        if (root._inlineMode === "rename" && root._inlineKind === "notebook") {
            if (!root._inlineNotebookId || root._inlineNotebookId === "") {
                cancelInlineEdit()
                return true
            }
            if (DataStore && DataStore.renameNotebook && text) {
                if (!DataStore.renameNotebook(root._inlineNotebookId, text)) return false
            }
            cancelInlineEdit()
            loadPagesFromStorage()
            emitPagesChangedSafe()
            return true
        }
        cancelInlineEdit()
        return true
    }

    function emitPagesChangedSafe() {
        if (root._pagesChangedEmitting) {
            root._pagesChangedPending = true
            return
        }

        root._pagesChangedEmitting = true
        root.pagesChanged()
        root._pagesChangedEmitting = false

        if (root._pagesChangedPending) {
            root._pagesChangedPending = false
            scheduleLater(() => root.emitPagesChangedSafe())
        }
    }

    function uiTreeName() {
        return root.objectName && root.objectName !== "" ? root.objectName : "<unnamed>"
    }

    function uiDebugPageTree(label, extra) {
        if (!root.debugUi) return
        let extraText = ""
        const payload = extra || {}
        for (const key in payload) {
            extraText += " " + key + "=" + payload[key]
        }
        console.log("DEBUG_UI: PageTree", label,
                    "tree=", uiTreeName(),
                    "sortMode=", root.sortMode,
                    "rootVisible=", root.visible,
                    "rootEnabled=", root.enabled,
                    "databaseActive=", root.databaseActive,
                    "modelCount=", pageModel ? pageModel.count : -1,
                    "visibleRows=", debugVisibleRowCount(),
                    "listVisible=", pageList ? pageList.visible : false,
                    "listCount=", pageList && pageList.count !== undefined ? pageList.count : -1,
                    "contentHeight=", pageList ? pageList.contentHeight : -1,
                    "height=", pageList ? pageList.height : -1,
                    "contentY=", pageList ? pageList.contentY : -1,
                    "currentIndex=", pageList ? currentListRow() : -1,
                    "selectedPageId=", root.selectedPageId || "",
                    extraText)
    }

    function logUiSortState(label) {
        uiDebugPageTree(label, {
            snapshotKeyLength: (root._lastTreeSnapshotKey || "").length,
            pendingViewportY: root._pendingViewportContentY
        })
    }

    function debugRowSummary(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return "<none>"
        const row = pageModel.get(rowIndex)
        if (!row) return "<missing>"
        return (row.kind || "page")
            + ":idx=" + rowIndex
            + ":pageId=" + (row.pageId || "")
            + ":notebookId=" + (row.notebookId || "")
            + ":title=" + (row.title || "")
            + ":visible=" + rowVisible(rowIndex)
    }

    function resetDragProfile() {
        root._dragProfileActive = false
        root._dragProfileSource = ""
        root._dragProfilePageId = ""
        root._dragProfileStartedAtMs = 0
        root._dragProfileLastMoveAtMs = 0
        root._dragProfileMoveCount = 0
        root._dragProfileSkippedMoveCount = 0
        root._dragProfileSlowMoveCount = 0
        root._dragProfilePlaceholderChanges = 0
        root._dragProfileTotalLookupMs = 0
        root._dragProfileMaxLookupMs = 0
        root._dragProfileMaxFrameGapMs = 0
    }

    function beginDragProfile(source, pageId) {
        if (!root.debugUi) return
        const now = Date.now()
        root._dragProfileActive = true
        root._dragProfileSource = source || ""
        root._dragProfilePageId = pageId || ""
        root._dragProfileStartedAtMs = now
        root._dragProfileLastMoveAtMs = now
        root._dragProfileMoveCount = 0
        root._dragProfileSkippedMoveCount = 0
        root._dragProfileSlowMoveCount = 0
        root._dragProfilePlaceholderChanges = 0
        root._dragProfileTotalLookupMs = 0
        root._dragProfileMaxLookupMs = 0
        root._dragProfileMaxFrameGapMs = 0
        root.uiDebugPageTree("drag:profileStart", {
            source: root._dragProfileSource,
            pageId: root._dragProfilePageId,
            slowFrameMs: root._dragProfileSlowFrameMs,
            slowLookupMs: root._dragProfileSlowLookupMs
        })
    }

    function recordDragProfileSkippedMove(source) {
        if (!root.debugUi || !root._dragProfileActive) return
        root._dragProfileSkippedMoveCount++
    }

    function recordDragProfileMove(source, targetLookupMs, placeholderChanged, targetIndex) {
        if (!root.debugUi || !root._dragProfileActive) return

        const now = Date.now()
        const frameGapMs = root._dragProfileLastMoveAtMs > 0 ? now - root._dragProfileLastMoveAtMs : 0
        root._dragProfileLastMoveAtMs = now
        root._dragProfileMoveCount++
        root._dragProfileTotalLookupMs += targetLookupMs
        root._dragProfileMaxLookupMs = Math.max(root._dragProfileMaxLookupMs, targetLookupMs)
        root._dragProfileMaxFrameGapMs = Math.max(root._dragProfileMaxFrameGapMs, frameGapMs)
        if (placeholderChanged) root._dragProfilePlaceholderChanges++

        if (frameGapMs >= root._dragProfileSlowFrameMs) {
            root._dragProfileSlowMoveCount++
            root.uiDebugPageTree("drag:profileSlowMove", {
                source: source || "",
                pageId: root._dragProfilePageId,
                frameGapMs: frameGapMs,
                targetLookupMs: targetLookupMs,
                targetIndex: targetIndex,
                placeholderChanged: placeholderChanged
            })
        } else if (targetLookupMs >= root._dragProfileSlowLookupMs) {
            root.uiDebugPageTree("drag:profileSlowLookup", {
                source: source || "",
                pageId: root._dragProfilePageId,
                targetLookupMs: targetLookupMs,
                targetIndex: targetIndex,
                placeholderChanged: placeholderChanged
            })
        }
    }

    function finishDragProfile(source, reason) {
        if (!root.debugUi || !root._dragProfileActive) {
            resetDragProfile()
            return
        }

        const durationMs = Math.max(0, Date.now() - root._dragProfileStartedAtMs)
        root.uiDebugPageTree("drag:profileSummary", {
            source: source || root._dragProfileSource,
            reason: reason || "",
            pageId: root._dragProfilePageId,
            durationMs: durationMs,
            moveCount: root._dragProfileMoveCount,
            skippedMoveCount: root._dragProfileSkippedMoveCount,
            slowMoveCount: root._dragProfileSlowMoveCount,
            maxFrameGapMs: root._dragProfileMaxFrameGapMs,
            totalLookupMs: root._dragProfileTotalLookupMs,
            maxLookupMs: root._dragProfileMaxLookupMs,
            avgLookupMs: root._dragProfileMoveCount > 0
                ? Math.round(root._dragProfileTotalLookupMs / root._dragProfileMoveCount)
                : 0,
            placeholderChanges: root._dragProfilePlaceholderChanges
        })
        resetDragProfile()
    }

    function debugTypeahead(label, extra) {
        if (!root.debugUi) return
        const payload = extra || {}
        payload.buffer = root._typeaheadBuffer
        payload.lastSingleChar = root._typeaheadLastSingleChar
        payload.pinnedByArrow = root._typeaheadPinnedByArrow
        payload.timerRunning = typeaheadTimer.running
        payload.popupOpened = typeaheadPopup.opened
        payload.currentKeyboardIndex = currentKeyboardIndex()
        payload.currentRow = debugRowSummary(currentKeyboardIndex())
        root.uiDebugPageTree("typeahead:" + label, payload)
    }

    Timer {
        id: typeaheadTimer
        interval: root.typeaheadTimeoutMs
        repeat: false
        onTriggered: {
            root.debugTypeahead("timerTriggered")
            root.clearTypeaheadSearch(false)
        }
    }

    Popup {
        id: typeaheadPopup
        objectName: "pageTreeTypeaheadPopup"
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        parent: Overlay.overlay
        x: root.typeaheadPopupPosition().x
        y: root.typeaheadPopupPosition().y
        width: Math.min(360, Math.max(240, root.width - 48))
        padding: ThemeManager.spacingMedium
        background: Rectangle {
            color: ThemeManager.surface
            radius: 8
            border.color: ThemeManager.border
            border.width: 1
        }
        onOpened: {
            root.debugTypeahead("popupOpened")
            root.scheduleLater(() => typeaheadSearchField.forceActiveFocus())
        }
        onClosed: {
            root.debugTypeahead("popupClosed:beforeReset")
            root._typeaheadBuffer = ""
            root._typeaheadPinnedByArrow = false
            typeaheadTimer.stop()
            root.debugTypeahead("popupClosed:afterReset")
        }

        ColumnLayout {
            width: parent.width
            spacing: ThemeManager.spacingSmall

            TextField {
                id: typeaheadSearchField
                objectName: "pageTreeTypeaheadSearchField"
                Layout.fillWidth: true
                readOnly: true
                selectByMouse: false
                text: root._typeaheadBuffer
                placeholderText: qsTr("Type page title")
                color: ThemeManager.text
                selectedTextColor: ThemeManager.text
                selectionColor: ThemeManager.accent
                background: Rectangle {
                    color: ThemeManager.background
                    radius: 6
                    border.color: typeaheadSearchField.activeFocus ? ThemeManager.accent : ThemeManager.border
                    border.width: typeaheadSearchField.activeFocus ? 2 : 1
                }
                Keys.onPressed: function(event) { root.handleTypeaheadPopupKey(event) }
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("Up/Down: previous/next match")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }
        }
    }

    Timer {
        id: viewportRestoreTimer
        interval: 16
        repeat: false
        onTriggered: root.applyPendingViewportRestore()
    }

    Timer {
        id: viewportClampTimer
        interval: 16
        repeat: false
        onTriggered: {
            root._viewportClampScheduled = false
            root.clampPageListViewport()
        }
    }

    Timer {
        id: viewportGuardTimer
        interval: 450
        repeat: false
        onTriggered: root._viewportGuardActive = false
    }

    Timer {
        id: loadPagesDebounceTimer
        interval: 40
        repeat: false
        onTriggered: {
            uiDebugPageTree("loadPagesDebounceTimer:triggered")
            if (DataStore && DataStore.schemaVersion >= 0) {
                root.loadPagesFromStorage()
                root.emitPagesChangedSafe()
            }
        }
    }

    function shouldDeferStorageReload() {
        return root.deferStorageReloads || !root.visible || root.width <= 0 || root.height <= 0
    }

    function deferStorageReload(reason) {
        root._storageReloadDeferred = true
        loadPagesDebounceTimer.stop()
        uiDebugPageTree("storageReload:deferred", { reason: reason || "" })
    }

    function isWorkspaceFileKind(kind) {
        return kind === "files-root" || kind === "file-folder" || kind === "file"
            || kind === "trash-root" || kind === "trash-item" || kind === "trash-page"
    }

    // Group and reference rows of the "Shared" section; none of them can receive a dropped page.
    function isSharedSectionKind(kind) {
        return (kind || "").indexOf("shared-") === 0
    }

    function workspaceRowHasMenu(kind, entry) {
        const e = entry || {}
        return kind === "file" || kind === "trash-item" || kind === "trash-page" || (kind === "file-folder" && !!e.documentId)
    }

    // A trashed page row stands for the page and its child pages, which went to Trash together.
    function trashedPageTitle(item) {
        const more = Math.max(0, (item.pageCount || 1) - 1)
        return more > 0 ? qsTr("%1 (+%n page(s))", "trashed page with its child pages", more).arg(item.title) : item.title
    }

    // Copied files, local links and trashed documents as tree rows, grouped after pages and the Shared section.
    // Markdown files under Files open as pages ("doc:<id>" or "link:<id>"); they are leaves.
    function isFilePageId(pageId) {
        return !!DataStore && !!pageId && DataStore.isFilePageId(pageId)
    }

    // Pages that ship with the app (the template variable reference): read-only and fixed in place.
    function isBuiltInPageId(pageId) {
        return !!DataStore && !!pageId && !!DataStore.isBuiltInPage && DataStore.isBuiltInPage(pageId)
    }

    function filePageIdForEntry(entry) {
        return DataStore && entry && entry.available ? DataStore.filePageIdForEntry(entry) : ""
    }

    function fileRowTitle(entry) {
        const name = entry.linkId ? entry.name + " → " + entry.target : entry.name
        return entry.available ? name : qsTr("%1 (unavailable)").arg(name)
    }

    function workspaceTreeRows() {
        if (!DataStore || DataStore.schemaVersion < 0) return []
        const hasFolder = DataStore.workspaceFolder.toString().length > 0
        let budget = root.workspaceFileRowLimit
        // Copied Markdown files placed in the page tree appear there instead of under Files.
        const placed = {}
        if (hasFolder) DataStore.filePages().forEach(page => { placed[page.pageId] = true })
        const fileRow = (entry, depth) => ({
            kind: entry.isDirectory && !entry.linkId ? "file-folder" : "file",
            notebookId: entry.linkId ? "link:" + entry.linkId : "file:" + entry.relativePath,
            title: root.fileRowTitle(entry),
            icon: entry.linkId ? "↗" : entry.isDirectory ? "📁" : root.filePageIdForEntry(entry) ? "📝" : "📎",
            depth: depth,
            expanded: false,
            entry: entry
        })
        const walk = (entries, depth) => entries.reduce((rows, entry) => {
            if (budget-- <= 0) return rows
            const children = entry.isDirectory && entry.available && !entry.linkId
                ? walk(DataStore.workspaceFileEntries(entry.relativePath), depth + 1) : []
            return rows.concat([fileRow(entry, depth)], children)
        }, [])
        const trashRow = entry => ({
            kind: "trash-item",
            notebookId: "trash:" + entry.documentId,
            title: entry.name,
            icon: entry.isDirectory ? "📁" : "📎",
            depth: 1,
            entry: Object.assign({ trashed: true, available: true }, entry)
        })
        const trashPageRow = item => ({
            kind: "trash-page",
            notebookId: "trash-page:" + item.pageId,
            title: root.trashedPageTitle(item),
            icon: item.icon || "📄",
            depth: 1,
            entry: Object.assign({ trashed: true, available: true }, item)
        })
        const group = (kind, title, icon, rows) => rows.length === 0 ? [] : [{
            kind: kind, notebookId: kind, title: title, icon: icon, depth: 0,
            expanded: kind === "files-root", entry: {}
        }].concat(rows)
        const roots = hasFolder ? DataStore.workspaceFileEntries("").filter(entry => !placed["doc:" + entry.documentId]) : []
        const trashed = (DataStore.trashedPages ? DataStore.trashedPages().map(trashPageRow) : [])
            .concat(hasFolder ? DataStore.trashedDocuments().map(trashRow) : [])
        return (hasFolder ? group("files-root", qsTr("Files"), "🗂", walk(roots.concat(DataStore.localLinks()), 1)) : [])
            .concat(group("trash-root", qsTr("Trash"), "🗑", trashed))
    }

    function workspaceRowEntry(kind, notebookId) {
        const idx = indexOfNodeKey(nodeKeyForParts(kind, "", notebookId))
        return idx >= 0 ? (pageModel.get(idx).entry || {}) : {}
    }

    // Markdown files open in Zinc; other files open with the platform handler; trashed documents
    // only offer Restore from the menu, and a trashed page opens its Restore / Delete menu.
    function activateWorkspaceRow(kind, notebookId) {
        if (kind === "trash-page") {
            openContextMenu(kind, "", notebookId, "")
            return true
        }
        if (kind !== "file") return false
        const entry = workspaceRowEntry(kind, notebookId)
        const filePageId = filePageIdForEntry(entry)
        if (filePageId) root.pageSelected(filePageId, entry.name)
        else if (root.filesController) root.filesController.openEntry(entry)
        return true
    }

    function requestStorageReload(reason) {
        if (shouldDeferStorageReload()) {
            deferStorageReload(reason)
            return
        }
        loadPagesDebounceTimer.restart()
    }

    function maybeFlushDeferredStorageReload() {
        if (!root._storageReloadDeferred) return
        if (shouldDeferStorageReload()) return
        root._storageReloadDeferred = false
        requestStorageReload("deferred-flush")
    }

    HoverHandler {
        id: pageTreeHoverHandler
        acceptedDevices: PointerDevice.Mouse
    }

    function movePageTo(parentKind, targetPageId, targetNotebookId, draggedPageId) {
        if (isBuiltInPageId(draggedPageId) || (parentKind === "page" && isBuiltInPageId(targetPageId))) return
        root.uiDebugPageTree("drag:movePageTo:start", {
            parentKind: parentKind,
            targetPageId: targetPageId || "",
            targetNotebookId: targetNotebookId || "",
            draggedId: draggedPageId || ""
        })
        if (!DataStore) {
            root.uiDebugPageTree("drag:movePageTo:abort", { reason: "missingDataStore" })
            return
        }
        if (!draggedPageId || draggedPageId === "") {
            root.uiDebugPageTree("drag:movePageTo:abort", { reason: "missingDraggedId" })
            return
        }
        if (parentKind === "page" && isFilePageId(targetPageId)) {
            root.uiDebugPageTree("drag:movePageTo:abort", { reason: "filePageIsLeaf" })
            return
        }

        const pages = getAllPages()
        const byId = {}
        const children = {}
        for (let i = 0; i < pages.length; i++) {
            const p = pages[i]
            byId[p.pageId] = p
            const parent = p.parentId || ""
            if (!children[parent]) children[parent] = []
            children[parent].push(p.pageId)
        }

        function descendantsOf(rootId) {
            const out = {}
            const stack = [rootId]
            out[rootId] = true
            while (stack.length > 0) {
                const cur = stack.pop()
                const kids = children[cur] || []
                for (let i = 0; i < kids.length; i++) {
                    const kid = kids[i]
                    if (out[kid]) continue
                    out[kid] = true
                    stack.push(kid)
                }
            }
            return out
        }

        function isDescendant(targetId, rootId) {
            let cur = byId[targetId]
            while (cur && cur.parentId && cur.parentId !== "") {
                if (cur.parentId === rootId) return true
                cur = byId[cur.parentId]
            }
            return false
        }

        const dragged = byId[draggedPageId]
        if (!dragged) {
            root.uiDebugPageTree("drag:movePageTo:abort", { reason: "draggedNotFound", draggedId: draggedPageId })
            return
        }

        let newParentId = ""
        let newNotebookId = ""

        if (parentKind === "page") {
            if (!targetPageId || targetPageId === "") {
                root.uiDebugPageTree("drag:movePageTo:abort", { reason: "missingTargetPage", draggedId: draggedPageId })
                return
            }
            if (targetPageId === draggedPageId) {
                root.uiDebugPageTree("drag:movePageTo:abort", { reason: "targetIsDraggedPage", draggedId: draggedPageId })
                return
            }
            if (isDescendant(targetPageId, draggedPageId)) {
                root.uiDebugPageTree("drag:movePageTo:abort", { reason: "targetIsDescendant", draggedId: draggedPageId, targetPageId: targetPageId })
                return
            }
            const target = byId[targetPageId]
            if (!target) {
                root.uiDebugPageTree("drag:movePageTo:abort", { reason: "targetNotFound", draggedId: draggedPageId, targetPageId: targetPageId })
                return
            }
            newParentId = targetPageId
            newNotebookId = target.notebookId || ""
        } else if (parentKind === "notebook") {
            newParentId = ""
            newNotebookId = targetNotebookId || ""
        } else {
            // Root drop => loose note
            newParentId = ""
            newNotebookId = ""
        }

        if (newParentId !== "") {
            const parentIndex = indexOfPageId(newParentId)
            if (parentIndex >= 0) {
                pageModel.setProperty(parentIndex, "expanded", true)
                persistExpandedState(snapshotExpandedState())
            }
        }

        let maxOrder = 0
        for (const id in byId) {
            if (id === draggedPageId) continue
            const p = byId[id]
            if (!p) continue
            if ((p.notebookId || "") !== newNotebookId) continue
            if ((p.parentId || "") !== newParentId) continue
            maxOrder = Math.max(maxOrder, p.sortOrder || 0)
        }

        const movedSet = descendantsOf(draggedPageId)
        for (const id in movedSet) {
            if (!byId[id]) continue
            byId[id].notebookId = newNotebookId
        }
        byId[draggedPageId].parentId = newParentId
        byId[draggedPageId].notebookId = newNotebookId
        byId[draggedPageId].sortOrder = maxOrder + 1

        const depthMemo = {}
        function depthOf(id) {
            if (depthMemo[id] !== undefined) return depthMemo[id]
            const p = byId[id]
            if (!p) return 0
            if (!p.parentId || p.parentId === "") {
                depthMemo[id] = (p.notebookId && p.notebookId !== "") ? 1 : 0
                return depthMemo[id]
            }
            depthMemo[id] = depthOf(p.parentId) + 1
            return depthMemo[id]
        }

        const updated = []
        for (const id in byId) {
            const p = byId[id]
            updated.push({
                pageId: p.pageId,
                notebookId: p.notebookId || "",
                title: p.title,
                parentId: p.parentId || "",
                depth: depthOf(p.pageId),
                sortOrder: p.sortOrder || 0
            })
        }

        root.uiDebugPageTree("drag:movePageTo:save", {
            draggedId: draggedPageId,
            newParentId: newParentId,
            newNotebookId: newNotebookId,
            newSortOrder: byId[draggedPageId].sortOrder || 0,
            updatedCount: updated.length
        })
        root._pendingDragVerification = {
            draggedId: draggedPageId,
            expectedParentId: newParentId,
            expectedNotebookId: newNotebookId,
            expectedSortOrder: byId[draggedPageId].sortOrder || 0,
            expectedDepth: depthOf(draggedPageId),
            targetKind: parentKind,
            targetPageId: targetPageId || "",
            targetNotebookId: targetNotebookId || "",
            targetTitle: (parentKind === "page" && byId[targetPageId]) ? (byId[targetPageId].title || "") : "",
            saveApi: DataStore.updatePageTreePlacements ? "updatePageTreePlacements" : "saveAllPages"
        }
        if (DataStore.updatePageTreePlacements) {
            DataStore.updatePageTreePlacements(updated)
        } else {
            DataStore.saveAllPages(updated)
        }
        root.verifyPendingDragMove("afterSaveCall")
    }

    function rowSummaryAtIndex(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return "<none>"
        const row = pageModel.get(rowIndex)
        if (!row) return "<missing>"
        return (row.kind || "page")
            + ":idx=" + rowIndex
            + ":pageId=" + (row.pageId || "")
            + ":parentId=" + (row.parentId || "")
            + ":notebookId=" + (row.notebookId || "")
            + ":depth=" + (row.depth || 0)
            + ":order=" + (row.sortOrder || 0)
            + ":visible=" + root.rowVisible(rowIndex)
            + ":expanded=" + !!row.expanded
            + ":title=" + (row.title || "")
    }

    function nearbyRowSummary(rowIndex) {
        if (rowIndex < 0) return "<not-in-model>"
        const parts = []
        const first = Math.max(0, rowIndex - 3)
        const last = Math.min(pageModel.count - 1, rowIndex + 3)
        for (let i = first; i <= last; i++) {
            parts.push(rowSummaryAtIndex(i))
        }
        return parts.join(" | ")
    }

    function verifyPendingDragMove(stage) {
        if (!root.debugUi) return
        const pending = root._pendingDragVerification
        if (!pending || !pending.draggedId) return

        let dbPage = {}
        if (DataStore && DataStore.getPage) {
            dbPage = DataStore.getPage(pending.draggedId) || {}
        }
        const modelIndex = indexOfPageId(pending.draggedId)
        const modelRow = modelIndex >= 0 ? pageModel.get(modelIndex) : {}
        const parentIndex = pending.expectedParentId ? indexOfPageId(pending.expectedParentId) : -1
        const parentRow = parentIndex >= 0 ? pageModel.get(parentIndex) : {}

        root.uiDebugPageTree("drag:verify:" + stage, {
            draggedId: pending.draggedId,
            saveApi: pending.saveApi || "",
            expectedParentId: pending.expectedParentId || "",
            expectedNotebookId: pending.expectedNotebookId || "",
            expectedDepth: pending.expectedDepth,
            expectedSortOrder: pending.expectedSortOrder,
            targetKind: pending.targetKind || "",
            targetPageId: pending.targetPageId || "",
            targetNotebookId: pending.targetNotebookId || "",
            targetTitle: pending.targetTitle || "",
            dbFound: !!dbPage.pageId,
            dbParentId: dbPage.parentId || "",
            dbNotebookId: dbPage.notebookId || "",
            dbDepth: dbPage.depth === undefined ? -1 : dbPage.depth,
            dbSortOrder: dbPage.sortOrder === undefined ? -1 : dbPage.sortOrder,
            dbUpdatedAt: dbPage.updatedAt || "",
            modelIndex: modelIndex,
            modelParentId: modelRow ? (modelRow.parentId || "") : "",
            modelNotebookId: modelRow ? (modelRow.notebookId || "") : "",
            modelDepth: modelRow && modelRow.depth !== undefined ? modelRow.depth : -1,
            modelSortOrder: modelRow && modelRow.sortOrder !== undefined ? modelRow.sortOrder : -1,
            modelVisible: modelIndex >= 0 ? root.rowVisible(modelIndex) : false,
            parentIndex: parentIndex,
            parentExpanded: parentRow ? !!parentRow.expanded : false,
            nearbyRows: nearbyRowSummary(modelIndex)
        })
    }

    function dragPlaceholderGapAtIndex(rowIndex) {
        if (!root._dragActive) return 0
        if (root._dragPlaceholderIndex !== rowIndex) return 0
        if (rowIndex < 0 || rowIndex >= pageModel.count) return 0
        const row = pageModel.get(rowIndex)
        if (!row || (row.pageId || "") === root._draggedPageId) return 0
        const rowItem = pageList && pageList.itemAtIndex ? listItemAtRow(rowIndex) : null
        if (rowItem && rowItem.dragPlaceholderGap !== undefined) return rowItem.dragPlaceholderGap
        const baseHeight = root._isMobile ? root.actionButtonSize : ThemeManager.treeRowHeight
        return Math.max(18, Math.min(baseHeight, root._inlineRowHeight))
    }

    function pointInsideDragPlaceholderGap(rowIndex, localY, contentY) {
        const gapHeight = root.dragPlaceholderGapAtIndex(rowIndex)
        if (gapHeight <= 0) return false
        if (!pageList || !pageList.itemAtIndex) return false

        const rowItem = listItemAtRow(rowIndex)
        if (!rowItem) return false

        const viewportTop = rowItem.mapToItem(pageList, 0, 0).y
        const rowLocalY = rowItem.mapFromItem(pageList, 0, localY).y
        const inRowLocalGap = rowLocalY >= 0 && rowLocalY < gapHeight
        const inViewportGap = localY >= viewportTop && localY < viewportTop + gapHeight
        const inContentGap = contentY >= rowItem.y && contentY < rowItem.y + gapHeight
        return inRowLocalGap || inViewportGap || inContentGap
    }

    function gapDropTargetForRow(row, fallbackIndex) {
        // Workspace file, trash and shared-section rows are not page containers.
        if (!row || isWorkspaceFileKind(row.kind) || isSharedSectionKind(row.kind) || row.isIncomingSharedPage
                || isBuiltInPageId(row.pageId)) {
            return {
                valid: false,
                index: fallbackIndex,
                kind: "root",
                pageId: "",
                notebookId: "",
                title: "",
                gapDrop: true,
                gapDropParentId: ""
            }
        }

        if (row.parentId && row.parentId !== "") {
            return {
                valid: true,
                index: fallbackIndex,
                kind: "page",
                pageId: row.parentId || "",
                notebookId: row.notebookId || "",
                title: "",
                gapDrop: true,
                gapDropParentId: row.parentId || ""
            }
        }

        return {
            valid: true,
            index: fallbackIndex,
            kind: row.notebookId && row.notebookId !== "" ? "notebook" : "root",
            pageId: "",
            notebookId: row.notebookId || "",
            title: "",
            gapDrop: true,
            gapDropParentId: ""
        }
    }

    function pageListDropTargetAtScene(sceneX, sceneY) {
        if (!pageList) {
            return { valid: false, index: -1, kind: "root", pageId: "", notebookId: "", title: "", localX: -1, localY: -1, contentIndex: -1, viewportIndex: -1 }
        }

        const local = pageList.mapFromItem(null, sceneX, sceneY)
        const contentY = local.y + pageList.contentY - minPageListContentY()
        const contentIndex = listRowAt(local.x, contentY)
        const viewportIndex = listRowAt(local.x, local.y)
        let idx = contentIndex
        if (idx < 0) idx = viewportIndex
        const insideGap = root.pointInsideDragPlaceholderGap(root._dragPlaceholderIndex, local.y, contentY)
        if (insideGap) {
            const gapTarget = root.gapDropTargetForRow(pageModel.get(root._dragPlaceholderIndex), root._dragPlaceholderIndex)
            gapTarget.localX = Math.round(local.x)
            gapTarget.localY = Math.round(local.y)
            gapTarget.contentY = Math.round(contentY)
            gapTarget.contentIndex = contentIndex
            gapTarget.viewportIndex = viewportIndex
            return gapTarget
        }
        const gapIndex = insideGap ? root._dragPlaceholderIndex : idx

        if (gapIndex < 0 || gapIndex >= pageModel.count) {
            return {
                valid: false,
                index: -1,
                kind: "root",
                pageId: "",
                notebookId: "",
                title: "",
                gapDrop: insideGap,
                localX: Math.round(local.x),
                localY: Math.round(local.y),
                contentY: Math.round(contentY),
                contentIndex: contentIndex,
                viewportIndex: viewportIndex
            }
        }

        const row = pageModel.get(gapIndex)
        return {
            valid: !!row && !isWorkspaceFileKind(row.kind) && !isSharedSectionKind(row.kind) && !row.isIncomingSharedPage
                && (insideGap || !isBuiltInPageId(row.pageId)),
            index: gapIndex,
            kind: insideGap ? "root" : (row ? (row.kind || "page") : "root"),
            pageId: insideGap ? "" : (row ? (row.pageId || "") : ""),
            notebookId: insideGap ? "" : (row ? (row.notebookId || "") : ""),
            title: insideGap ? "" : (row ? (row.title || "") : ""),
            gapDrop: insideGap,
            gapDropParentId: "",
            localX: Math.round(local.x),
            localY: Math.round(local.y),
            contentY: Math.round(contentY),
            contentIndex: contentIndex,
            viewportIndex: viewportIndex
        }
    }

    // The lifted chip is drawn by a root-level overlay positioned from the scene pointer. A chip inside
    // the row drifts away from the cursor as the source row collapses, placeholders open above it, or
    // the list scrolls underneath it.
    function beginPageDrag(source, pageId, chip, sceneX, sceneY, hotSpotX, hotSpotY) {
        root._dragActive = true
        root._draggedPageId = pageId
        root._dragSource = source
        root._dragChip = chip
        root._dragHotSpotX = hotSpotX
        root._dragHotSpotY = hotSpotY
        root._dragKeepRowsAlive = false
        root._autoScrollVelocity = 0
        root._dragStartContentY = pageList ? pageList.contentY : 0
        root._dragLastPlaceholderUpdateAtMs = Date.now()
        root.beginDragProfile(source, pageId)
        root.updateDragPointerAtScene(sceneX, sceneY)
        root.updateDragPlaceholderAtScene(sceneX, sceneY)
    }

    function updateDragPointerAtScene(sceneX, sceneY) {
        root._dragSceneX = sceneX
        root._dragSceneY = sceneY
        const local = root.mapFromItem(null, sceneX, sceneY)
        root._dragPointerX = local.x
        root._dragPointerY = local.y
    }

    function resetPageDragState() {
        root._dragActive = false
        root._dragY = 0
        root._dragHotSpotX = 0
        root._dragHotSpotY = 0
        root._draggedPageId = ""
        root._dragSource = ""
        root._dragPlaceholderIndex = -1
        root._dragLastPlaceholderUpdateAtMs = 0
        root._dragKeepRowsAlive = false
        root._autoScrollVelocity = 0
    }

    function endPageDrag(source, sceneX, sceneY) {
        const draggedPageId = root._draggedPageId
        const finishes = draggedPageId !== "" && root._dragSource === source
        // Keep the placeholder active until release hit testing can resolve gap drops.
        if (finishes) root.finishPageDragFromScene(draggedPageId, sceneX, sceneY, source + "Release")
        root.finishDragProfile(source, finishes ? "release" : "cancel")
        root.resetPageDragState()
    }

    // Signed scroll speed (px/s) for a drag pointer at localY in a list of viewHeight: zero outside the
    // edge bands, then a quadratic ramp so the first few pixels of a band nudge gently and the edge itself
    // (or anywhere past it) runs at full speed.
    function autoScrollTargetVelocity(localY, viewHeight) {
        const zone = root._autoScrollZone
        if (zone <= 0 || viewHeight <= 0) return 0
        const intoTop = (zone - localY) / zone
        const intoBottom = (localY - (viewHeight - zone)) / zone
        const depth = Math.max(intoTop, intoBottom)
        if (depth <= 0) return 0
        const t = Math.min(1, depth)
        const speed = root._autoScrollMaxSpeed * t * t
        return intoTop >= intoBottom ? -speed : speed
    }

    function stepDragAutoScroll(frameSeconds) {
        if (!root._dragActive || !pageList) return
        const dt = Math.min(0.05, Math.max(0, frameSeconds))
        const local = pageList.mapFromItem(null, root._dragSceneX, root._dragSceneY)
        const overList = local.x >= 0 && local.x < pageList.width
        const target = overList ? root.autoScrollTargetVelocity(local.y, pageList.height) : 0
        // Ease toward the target so scrolling glides in and out instead of lurching.
        let velocity = root._autoScrollVelocity + (target - root._autoScrollVelocity) * Math.min(1, dt * 14)
        if (target === 0 && Math.abs(velocity) < 4) velocity = 0
        const nextY = root.clampPageListContentY(pageList.contentY + velocity * dt)
        // Settle at the ends of the list so the edge glow fades instead of pushing against the bound.
        if (velocity !== 0 && Math.abs(nextY - pageList.contentY) < 0.01) velocity = 0
        root._autoScrollVelocity = velocity
        if (nextY !== pageList.contentY) pageList["contentY"] = nextY
    }

    // Re-resolve the drop target under a stationary pointer after the list scrolls beneath it.
    function refreshDragAfterScroll() {
        if (!root._dragActive) return
        // Small shifts come from rows collapsing or placeholders opening; only real scrolling risks recycling.
        // Trip well inside the one-screen cacheBuffer so the dragged row is still alive when it does.
        if (!root._dragKeepRowsAlive && Math.abs(pageList.contentY - root._dragStartContentY) > pageList.height / 2) {
            root._dragKeepRowsAlive = true
        }
        root.updateDragPlaceholderAtScene(root._dragSceneX, root._dragSceneY)
    }

    function updateDragPlaceholderAtScene(sceneX, sceneY) {
        if (!root._dragActive || !root._draggedPageId) {
            if (root._dragPlaceholderIndex !== -1) root._dragPlaceholderIndex = -1
            return
        }

        const t0 = root.debugUi ? Date.now() : 0
        const target = pageListDropTargetAtScene(sceneX, sceneY)
        const targetLookupMs = root.debugUi ? Date.now() - t0 : 0
        const nextIndex = target.valid && target.pageId !== root._draggedPageId ? target.index : -1
        const changed = root._dragPlaceholderIndex !== nextIndex
        if (changed) root._dragPlaceholderIndex = nextIndex
        root.recordDragProfileMove(root._dragSource, targetLookupMs, changed, nextIndex)
    }

    function finishPageDragFromScene(draggedPageId, sceneX, sceneY, source) {
        if (!draggedPageId || draggedPageId === "") return

        const local = pageList ? pageList.mapFromItem(null, sceneX, sceneY) : null
        if (!local || local.x < 0 || local.y < 0 || local.x >= pageList.width || local.y >= pageList.height) {
            // Released outside the tree: leave the page where it was.
            root.uiDebugPageTree("drag:releaseOutsideList", {
                source: source || "",
                draggedId: draggedPageId,
                sceneX: Math.round(sceneX),
                sceneY: Math.round(sceneY)
            })
            return
        }

        const target = pageListDropTargetAtScene(sceneX, sceneY)
        root.uiDebugPageTree("drag:releaseResolved", {
            source: source || "",
            draggedId: draggedPageId,
            sceneX: Math.round(sceneX),
            sceneY: Math.round(sceneY),
            localX: target.localX,
            localY: target.localY,
            contentY: target.contentY,
            targetIndex: target.index,
            contentIndex: target.contentIndex,
            viewportIndex: target.viewportIndex,
            targetKind: target.kind,
            targetPageId: target.pageId,
            targetNotebookId: target.notebookId,
            targetTitle: target.title,
            targetGapDrop: target.gapDrop,
            targetGapDropParentId: target.gapDropParentId
        })

        if (target.valid) {
            root.movePageTo(target.kind, target.pageId, target.notebookId, draggedPageId)
            return
        }
        // A row that cannot hold pages (files, shared section) cancels; only empty space below the rows means root.
        if (target.index >= 0 || target.gapDrop) return

        root.movePageTo("root", "", "", draggedPageId)
    }

    function importDroppedFiles(fileUrls, targetKind, targetPageId, targetNotebookId) {
        if (!DataStore || !DataStore.importPagesFromFiles) return
        if (!fileUrls || fileUrls.length === 0) return

        let parentId = ""
        let notebookId = ""
        if (targetKind === "page") {
            parentId = targetPageId || ""
            notebookId = targetNotebookId || ""
        } else if (targetKind === "notebook") {
            notebookId = targetNotebookId || ""
        }

        const imported = DataStore.importPagesFromFiles(fileUrls, parentId, notebookId)
        if (!imported || imported.length === 0) return

        loadPagesFromStorage()
        emitPagesChangedSafe()

        const firstImported = imported[0] || ""
        if (firstImported && firstImported !== "") {
            root.selectedPageId = firstImported
            const importedIndex = indexOfPageId(firstImported)
            if (importedIndex >= 0) {
                setSingleSelectionAtIndex(importedIndex)
                setCurrentListRow(importedIndex)
            }
            const row = DataStore.getPage(firstImported)
            const title = row && row.title ? row.title : Placeholders.untitledPage
            root.pageSelected(firstImported, title)
        }
    }

    function indexOfPageId(pageId) {
        if (!pageId || pageId === "") return -1
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "page" && row.pageId === pageId) return i
        }
        return -1
    }

    function indexOfNotebookId(notebookId) {
        if (!notebookId || notebookId === "") return -1
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "notebook" && row.notebookId === notebookId) return i
        }
        return -1
    }

    function indexOfFirstNotebookRow() {
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "notebook") return i
        }
        return -1
    }

    function nodeKeyForParts(kind, pageId, notebookId) {
        const rowKind = (kind || "page") + ""
        if (rowKind === "page") return "page:" + (pageId || "")
        return rowKind + ":" + (notebookId || "")
    }

    function nodeKeyForRow(row) {
        if (!row) return ""
        return nodeKeyForParts(row.kind || "page", row.pageId || "", row.notebookId || "")
    }

    function nodeKeyForIndex(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return ""
        return nodeKeyForRow(pageModel.get(rowIndex))
    }

    function indexOfNodeKey(nodeKey) {
        if (!nodeKey) return -1
        for (let i = 0; i < pageModel.count; i++) {
            if (nodeKeyForRow(pageModel.get(i)) === nodeKey) return i
        }
        return -1
    }

    function selectedNodeCount() {
        return selectedNodeKeys ? selectedNodeKeys.length : 0
    }

    function isNodeKeySelected(nodeKey) {
        if (!nodeKey || !selectedNodeKeys) return false
        return selectedNodeKeys.indexOf(nodeKey) >= 0
    }

    function isRowSelectedAtIndex(rowIndex) {
        return isNodeKeySelected(nodeKeyForIndex(rowIndex))
    }

    function setSelectionKeys(keys) {
        const dedup = []
        const seen = {}
        const list = keys || []
        for (let i = 0; i < list.length; i++) {
            const key = list[i] || ""
            if (key === "" || seen[key]) continue
            seen[key] = true
            dedup.push(key)
        }
        root.selectedNodeKeys = dedup
    }

    function setSingleSelectionAtIndex(rowIndex) {
        const key = nodeKeyForIndex(rowIndex)
        if (key === "") {
            setSelectionKeys([])
            return
        }
        setSelectionKeys([key])
        root._selectionAnchorIndex = rowIndex
    }

    function toggleSelectionAtIndex(rowIndex) {
        const key = nodeKeyForIndex(rowIndex)
        if (key === "") return
        const next = (root.selectedNodeKeys || []).slice()
        const pos = next.indexOf(key)
        if (pos >= 0) {
            next.splice(pos, 1)
        } else {
            next.push(key)
        }
        setSelectionKeys(next)
        root._selectionAnchorIndex = rowIndex
    }

    function selectRangeToIndex(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return
        let anchor = root._selectionAnchorIndex
        if (anchor < 0 || anchor >= pageModel.count || !rowVisible(anchor)) {
            anchor = currentKeyboardIndex()
        }
        if (anchor < 0 || anchor >= pageModel.count || !rowVisible(anchor)) {
            setSingleSelectionAtIndex(rowIndex)
            return
        }
        const start = Math.min(anchor, rowIndex)
        const end = Math.max(anchor, rowIndex)
        const range = []
        for (let i = start; i <= end; i++) {
            if (!rowVisible(i)) continue
            const key = nodeKeyForIndex(i)
            if (key !== "") range.push(key)
        }
        setSelectionKeys(range)
    }

    function ensureContextTargetSelected(kind, pageId, notebookId, rowIndex) {
        const key = nodeKeyForParts(kind, pageId, notebookId)
        if (!isNodeKeySelected(key)) {
            if (rowIndex >= 0) {
                setSingleSelectionAtIndex(rowIndex)
            } else {
                setSelectionKeys([key])
            }
        } else if (rowIndex >= 0 && root._selectionAnchorIndex < 0) {
            root._selectionAnchorIndex = rowIndex
        }
    }

    function selectedRowsSnapshot() {
        const out = []
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (!row) continue
            if (!isNodeKeySelected(nodeKeyForRow(row))) continue
            out.push({
                kind: row.kind || "page",
                pageId: row.pageId || "",
                notebookId: row.notebookId || "",
                parentId: row.parentId || ""
            })
        }
        return out
    }

    function selectedNotebookIdsForDelete() {
        const rows = selectedRowsSnapshot()
        const out = []
        const seen = {}
        for (let i = 0; i < rows.length; i++) {
            const row = rows[i] || {}
            if (row.kind !== "notebook" || !row.notebookId || seen[row.notebookId]) continue
            seen[row.notebookId] = true
            out.push(row.notebookId)
        }
        return out
    }

    function selectedPageIdsForDelete() {
        const rows = selectedRowsSnapshot()
        const selectedNotebooks = {}
        const notebookIds = selectedNotebookIdsForDelete()
        for (let i = 0; i < notebookIds.length; i++) {
            selectedNotebooks[notebookIds[i]] = true
        }
        const selectedPages = {}
        for (let i = 0; i < rows.length; i++) {
            const row = rows[i] || {}
            if (row.kind !== "page" || !row.pageId || isFilePageId(row.pageId) || isBuiltInPageId(row.pageId)) continue
            if (row.notebookId && selectedNotebooks[row.notebookId]) continue
            selectedPages[row.pageId] = row
        }

        const topLevel = []
        for (const pageId in selectedPages) {
            let keep = true
            let parentId = selectedPages[pageId].parentId || ""
            while (parentId !== "") {
                if (selectedPages[parentId]) {
                    keep = false
                    break
                }
                const parentRowIndex = indexOfPageId(parentId)
                if (parentRowIndex < 0) break
                const parentRow = pageModel.get(parentRowIndex)
                if (!parentRow) break
                parentId = parentRow.parentId || ""
            }
            if (keep) topLevel.push(pageId)
        }
        return topLevel
    }

    function deleteSelectedItems() {
        const notebookIds = selectedNotebookIdsForDelete()
        const toDelete = selectedPageIdsForDelete()
        if (notebookIds.length <= 0 && toDelete.length <= 0) return
        const viewportSnapshot = snapshotPageListViewport()
        if (viewportSnapshot && viewportSnapshot.valid) {
            root._pendingViewportContentY = viewportSnapshot.contentY
        }
        for (let i = 0; i < notebookIds.length; i++) {
            if (DataStore && DataStore.deleteNotebook) {
                DataStore.deleteNotebook(notebookIds[i], true)
            }
        }
        for (let i = 0; i < toDelete.length; i++) {
            deletePageWithOptions(toDelete[i], {
                preserveViewport: true,
                viewportSnapshot: viewportSnapshot
            })
        }
        setSelectionKeys([])
    }

    function hasDeletableSelectedItems() {
        return selectedNotebookIdsForDelete().length > 0 || selectedPageIdsForDelete().length > 0
    }

    function nextVisibleIndex(fromIndex) {
        for (let i = fromIndex + 1; i < pageModel.count; i++) {
            if (rowVisible(i)) return i
        }
        return -1
    }

    function previousVisibleIndex(fromIndex) {
        for (let i = fromIndex - 1; i >= 0; i--) {
            if (rowVisible(i)) return i
        }
        return -1
    }

    function nextVisiblePageIndex(fromIndex) {
        for (let i = fromIndex + 1; i < pageModel.count; i++) {
            if (!rowVisible(i)) continue
            const row = pageModel.get(i)
            if (row && row.kind === "page") return i
        }
        return -1
    }

    function previousVisiblePageIndex(fromIndex) {
        for (let i = fromIndex - 1; i >= 0; i--) {
            if (!rowVisible(i)) continue
            const row = pageModel.get(i)
            if (row && row.kind === "page") return i
        }
        return -1
    }

    // pageList shows visibleRows, so its indices count visible rows only; the rest of the tree
    // works in pageModel rows. These helpers convert at the ListView boundary.
    function currentListRow() {
        return pageList ? visibleRows.mapToSourceRow(pageList.currentIndex) : -1
    }

    function setCurrentListRow(rowIndex) {
        pageList.currentIndex = visibleRows.mapFromSourceRow(rowIndex)
    }

    function listItemAtRow(rowIndex) {
        const viewIndex = visibleRows.mapFromSourceRow(rowIndex)
        return viewIndex >= 0 ? pageList.itemAtIndex(viewIndex) : null
    }

    function positionListAtRow(rowIndex, mode) {
        const viewIndex = visibleRows.mapFromSourceRow(rowIndex)
        if (viewIndex >= 0) pageList.positionViewAtIndex(viewIndex, mode)
    }

    function listRowAt(x, y) {
        return visibleRows.mapToSourceRow(pageList.indexAt(x, y))
    }

    function currentKeyboardIndex() {
        if (currentListRow() >= 0) return currentListRow()
        return indexOfPageId(root.selectedPageId)
    }

    function normalizeTypeaheadText(text) {
        const value = (text || "") + ""
        return root.typeaheadCaseSensitive ? value : value.toLowerCase()
    }

    function rowMatchesPrefix(rowIndex, query) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return false
        if (!root.typeaheadSearchCollapsed && !rowVisible(rowIndex)) return false
        const row = pageModel.get(rowIndex)
        if (!row || row.kind !== "page") return false
        const title = normalizeTypeaheadText(row.title || "")
        return query !== "" && title.indexOf(query) === 0
    }

    function findTypeaheadMatch(query, startExclusiveIndex) {
        if (!query || query === "" || pageModel.count <= 0) return -1
        const total = pageModel.count
        const start = (startExclusiveIndex >= -1 && startExclusiveIndex < total) ? startExclusiveIndex : -1
        for (let offset = 1; offset <= total; offset++) {
            const idx = (start + offset) % total
            if (rowMatchesPrefix(idx, query)) return idx
        }
        return -1
    }

    function findTypeaheadMatchInDirection(query, startExclusiveIndex, direction) {
        if (!query || query === "" || pageModel.count <= 0) return -1
        if (direction >= 0) return findTypeaheadMatch(query, startExclusiveIndex)
        const total = pageModel.count
        const start = (startExclusiveIndex >= 0 && startExclusiveIndex < total) ? startExclusiveIndex : 0
        for (let offset = 1; offset <= total; offset++) {
            const idx = (start - offset + total) % total
            if (rowMatchesPrefix(idx, query)) return idx
        }
        return -1
    }

    function showTypeaheadPopup() {
        if (!typeaheadPopup.opened) typeaheadPopup.open()
        const pos = root.typeaheadPopupPosition()
        typeaheadPopup.x = pos.x
        typeaheadPopup.y = pos.y
        root.debugTypeahead("showPopup", { popupX: typeaheadPopup.x, popupY: typeaheadPopup.y })
        root.scheduleLater(() => typeaheadSearchField.forceActiveFocus())
    }

    function typeaheadPopupPosition() {
        const overlay = typeaheadPopup.parent
        const overlayWidth = overlay ? overlay.width : root.width
        const overlayHeight = overlay ? overlay.height : root.height
        const margin = ThemeManager.spacingSmall
        const treeTopLeft = root.mapToItem(overlay, 0, 0)
        const treeRight = treeTopLeft.x + root.width
        const popupWidth = typeaheadPopup && typeaheadPopup.width > 0
            ? typeaheadPopup.width
            : Math.min(360, Math.max(240, root.width - 48))
        const popupHeight = typeaheadPopup && typeaheadPopup.height > 0 ? typeaheadPopup.height : 96
        let x = treeRight + margin
        if (x + popupWidth > overlayWidth - margin) {
            x = treeTopLeft.x - popupWidth - margin
        }
        if (x < margin) {
            x = Math.max(margin, overlayWidth - popupWidth - margin)
        }

        let y = treeTopLeft.y + Math.min(root.height * 0.25, 120)
        const idx = currentKeyboardIndex()
        if (idx >= 0 && pageList && pageList.itemAtIndex) {
            const item = listItemAtRow(idx)
            if (item) {
                const itemTopLeft = item.mapToItem(overlay, 0, 0)
                y = itemTopLeft.y + Math.max(0, (item.height - popupHeight) / 2)
            }
        }
        y = Math.max(margin, Math.min(y, overlayHeight - popupHeight - margin))
        return { x: Math.round(x), y: Math.round(y) }
    }

    function clearTypeaheadSearch(refocusTree) {
        root.debugTypeahead("clear:before", { refocusTree: refocusTree })
        root._typeaheadBuffer = ""
        root._typeaheadPinnedByArrow = false
        typeaheadTimer.stop()
        if (typeaheadPopup.opened) typeaheadPopup.close()
        if (refocusTree) root.focusTree()
        root.debugTypeahead("clear:after", { refocusTree: refocusTree })
    }

    function trimTypeaheadQuery() {
        root.debugTypeahead("trim:before")
        if (root._typeaheadBuffer.length <= 1) {
            root.clearTypeaheadSearch(true)
            return true
        }
        root._typeaheadBuffer = root._typeaheadBuffer.slice(0, root._typeaheadBuffer.length - 1)
        root.selectTypeaheadMatch(1)
        typeaheadTimer.restart()
        root.showTypeaheadPopup()
        root.debugTypeahead("trim:after")
        return true
    }

    function handleTypeaheadPopupKey(event) {
        root.debugTypeahead("popupKey", { key: event.key, text: event.text || "", modifiers: event.modifiers })
        if (event.key === Qt.Key_Escape) {
            event.accepted = true
            root.clearTypeaheadSearch(true)
            return
        }
        if (event.key === Qt.Key_Up) {
            event.accepted = true
            root.selectTypeaheadMatch(-1)
            return
        }
        if (event.key === Qt.Key_Down) {
            event.accepted = true
            root.selectTypeaheadMatch(1)
            return
        }
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            event.accepted = true
            root.activateCurrentKeyboardRowFromTypeahead()
            return
        }
        if (event.key === Qt.Key_Backspace) {
            event.accepted = true
            root.trimTypeaheadQuery()
            return
        }
        if (root.handleTypeahead(event)) {
            event.accepted = true
        }
    }

    function selectTypeaheadMatch(direction) {
        const query = root._typeaheadBuffer
        if (!query || query === "") {
            root.debugTypeahead("selectMatch:emptyQuery", { direction: direction })
            return false
        }
        const current = currentKeyboardIndex()
        const start = current >= 0 ? current : (direction >= 0 ? -1 : pageModel.count)
        const matchIndex = findTypeaheadMatchInDirection(query, start, direction)
        root.debugTypeahead("selectMatch:lookup", {
            query: query,
            direction: direction,
            startIndex: start,
            matchIndex: matchIndex,
            matchRow: debugRowSummary(matchIndex)
        })
        if (matchIndex >= 0) {
            revealTypeaheadMatch(matchIndex)
            root._typeaheadPinnedByArrow = true
            root.showTypeaheadPopup()
            typeaheadTimer.stop()
            root.debugTypeahead("selectMatch:focused", {
                direction: direction,
                matchIndex: matchIndex,
                matchRow: debugRowSummary(matchIndex)
            })
            return true
        }
        root.debugTypeahead("selectMatch:noMatch", { query: query, direction: direction, startIndex: start })
        return false
    }

    function activateCurrentKeyboardRowFromTypeahead() {
        const idx = currentListRow() >= 0 ? currentListRow() : indexOfPageId(root.selectedPageId)
        root.debugTypeahead("activate:beforeClear", { activateIndex: idx, activateRow: debugRowSummary(idx) })
        root.clearTypeaheadSearch(false)
        if (idx < 0 || idx >= pageModel.count) {
            root.debugTypeahead("activate:invalidIndex", { activateIndex: idx })
            return false
        }
        if (!rowVisible(idx)) {
            root.debugTypeahead("activate:hiddenRow", { activateIndex: idx, activateRow: debugRowSummary(idx) })
            return false
        }
        const page = pageModel.get(idx)
        if (!page) {
            root.debugTypeahead("activate:missingRow", { activateIndex: idx })
            return false
        }
        root.activateRow(page.kind || "page", page.pageId || "", page.notebookId || "", page.title || "")
        if (page.kind === "page") {
            root.pageActivatedByKeyboard(page.pageId, page.title)
        }
        root.debugTypeahead("activate:after", { activateIndex: idx, activateRow: debugRowSummary(idx) })
        return true
    }

    function handleTypeahead(event) {
        if (root._inlineMode !== "") {
            root.debugTypeahead("keyIgnored:inlineMode", { key: event.key, text: event.text || "", inlineMode: root._inlineMode })
            return false
        }
        const mod = event.modifiers
        if (mod & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) {
            root.debugTypeahead("keyIgnored:modifier", { key: event.key, text: event.text || "", modifiers: mod })
            return false
        }
        const text = (event.text || "")
        if (text.length !== 1) {
            root.debugTypeahead("keyIgnored:textLength", { key: event.key, text: text, textLength: text.length })
            return false
        }
        if (text === " " && root._typeaheadBuffer === "") {
            root.debugTypeahead("keyIgnored:leadingSpace", { key: event.key, text: text })
            return false
        }
        if (text !== " " && text.trim() === "") {
            root.debugTypeahead("keyIgnored:blank", { key: event.key, text: text })
            return false
        }

        const normalizedChar = normalizeTypeaheadText(text)
        const hasActiveSequence = root._typeaheadBuffer !== "" && (typeaheadTimer.running || typeaheadPopup.opened)
        const query = hasActiveSequence ? (root._typeaheadBuffer + normalizedChar) : normalizedChar
        const cycleSingleChar = !hasActiveSequence
            && root._typeaheadLastSingleChar !== ""
            && root._typeaheadLastSingleChar === normalizedChar
        const current = currentKeyboardIndex()
        const start = cycleSingleChar ? current : (current - 1)
        const matchIndex = findTypeaheadMatch(query, start)
        root.debugTypeahead("keyLookup", {
            key: event.key,
            text: text,
            normalizedChar: normalizedChar,
            query: query,
            hasActiveSequence: hasActiveSequence,
            cycleSingleChar: cycleSingleChar,
            startIndex: start,
            matchIndex: matchIndex,
            matchRow: debugRowSummary(matchIndex)
        })

        if (matchIndex >= 0) {
            revealTypeaheadMatch(matchIndex)
            root.debugTypeahead("keyFocused", { query: query, matchIndex: matchIndex, matchRow: debugRowSummary(matchIndex) })
        } else {
            root.debugTypeahead("keyNoMatch", { query: query, startIndex: start })
        }

        root._typeaheadBuffer = query
        if (!hasActiveSequence && query.length === 1) {
            root._typeaheadLastSingleChar = query
        }
        if (root._typeaheadPinnedByArrow) {
            typeaheadTimer.stop()
        } else {
            typeaheadTimer.restart()
        }
        root.showTypeaheadPopup()
        root.debugTypeahead("keyAccepted", { query: query, matchIndex: matchIndex })
        return true
    }

    function revealTypeaheadMatch(rowIndex) {
        expandAncestorsOfRow(rowIndex)
        highlightIndex(rowIndex)
        jumpToRow(rowIndex)
    }

    function expandAncestorsOfRow(rowIndex) {
        let ancestor = parentIndexForRow(rowIndex)
        while (ancestor >= 0) {
            setExpandedAtIndex(ancestor, true)
            ancestor = parentIndexForRow(ancestor)
        }
    }

    // Expands collapsed ancestors, selects the page and centers it in the list.
    function revealPage(pageId) {
        const rowIndex = indexOfPageId(pageId || "")
        if (rowIndex < 0) return false
        expandAncestorsOfRow(rowIndex)
        if (!highlightIndex(rowIndex)) return false
        root.selectedPageId = pageId
        pageList.forceLayout()
        pageList.cancelFlick()
        positionListAtRow(rowIndex, ListView.Center)
        pageList["contentY"] = clampPageListContentY(pageList.contentY)
        return true
    }

    function jumpToRow(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) {
            root.debugTypeahead("jump:invalidIndex", { rowIndex: rowIndex })
            return
        }
        if (!pageList || pageList.count <= 0) {
            root.debugTypeahead("jump:noList", { rowIndex: rowIndex })
            return
        }
        pageList.cancelFlick()
        positionListAtRow(rowIndex, ListView.Contain)
        setTypeaheadViewportY(pageList.contentY, "contain")
        root.debugTypeahead("jump:contain", { rowIndex: rowIndex })
    }

    function setTypeaheadViewportY(y, label) {
        if (!pageList) return
        const targetY = clampPageListContentY(y)
        if (Math.abs(targetY - pageList.contentY) > 0.5) {
            pageList["contentY"] = targetY
        }
        root.debugTypeahead("jump:boundedViewport", {
            label: label,
            requestedY: y,
            targetY: targetY
        })
    }

    function estimatedVisibleRowStepCount() {
        const rowHeight = collapsed
            ? 32
            : (root._isMobile ? root.actionButtonSize : ThemeManager.treeRowHeight)
        const approxGap = 2
        const perRow = Math.max(1, rowHeight + approxGap)
        const viewHeight = Math.max(1, pageList.height)
        return Math.max(1, Math.floor(viewHeight / perRow))
    }

    function pageStepIndex(fromIndex, direction) {
        const stepCount = estimatedVisibleRowStepCount()
        let idx = fromIndex
        for (let i = 0; i < stepCount; i++) {
            const next = direction >= 0 ? nextVisiblePageIndex(idx) : previousVisiblePageIndex(idx)
            if (next < 0) break
            idx = next
        }
        return idx
    }

    function navigatePageByScreen(direction) {
        const from = currentKeyboardIndex()
        if (from < 0) {
            const target = direction >= 0 ? nextVisiblePageIndex(-1) : previousVisiblePageIndex(pageModel.count)
            const selected = selectIndex(target)
            if (selected) jumpToRow(target)
            return selected
        }
        const target = pageStepIndex(from, direction)
        if (target < 0 || target === from) return false
        const selected = selectIndex(target)
        if (selected) jumpToRow(target)
        return selected
    }

    function navigateToBoundary(direction) {
        const target = direction < 0 ? nextVisiblePageIndex(-1) : previousVisiblePageIndex(pageModel.count)
        if (target < 0) return false
        const selected = selectIndex(target)
        if (selected) jumpToRow(target)
        return selected
    }

    function focusTree() {
        syncCurrentIndexToSelection()
        pageList.focus = true
        pageList.forceActiveFocus()
    }

    function applyLeftClickFocusBehavior(kind) {
        if (root.leftClickFocusBehavior === "tree") {
            pageList.focus = true
            pageList.forceActiveFocus()
            return
        }
        if ((kind || "page") === "page") {
            root.editorFocusRequested()
        }
    }

    function syncCurrentIndexToSelection() {
        const idx = indexOfPageId(root.selectedPageId)
        if (idx >= 0) {
            setCurrentListRow(idx)
            setSingleSelectionAtIndex(idx)
            return
        }
        const first = nextVisibleIndex(-1)
        if (first >= 0) {
            setCurrentListRow(first)
            setSingleSelectionAtIndex(first)
        }
    }

    function highlightIndex(idx) {
        if (idx < 0 || idx >= pageModel.count) return false
        if (!rowVisible(idx)) return false
        setCurrentListRow(idx)
        setSingleSelectionAtIndex(idx)
        return true
    }

    function selectIndex(idx) {
        if (!highlightIndex(idx)) return false
        const row = pageModel.get(idx)
        if (row.kind === "page") root.selectedPageId = row.pageId
        return true
    }

    function parentIndex(childIndex) {
        if (childIndex < 0 || childIndex >= pageModel.count) return -1
        const row = pageModel.get(childIndex)
        if (!row || !row.parentId || row.parentId === "") return -1
        return indexOfPageId(row.parentId)
    }

    function parentIndexForRow(childIndex) {
        if (childIndex < 0 || childIndex >= pageModel.count) return -1
        const row = pageModel.get(childIndex)
        if (!row) return -1
        if (row.depth <= 0) return -1
        if (row.kind === "page") {
            if (row.parentId && row.parentId !== "") return indexOfPageId(row.parentId)
            if (row.depth === 1 && row.notebookId && row.notebookId !== "") return indexOfNotebookId(row.notebookId)
        }
        for (let i = childIndex - 1; i >= 0; i--) {
            const candidate = pageModel.get(i)
            if (candidate && candidate.depth === row.depth - 1) return i
        }
        return -1
    }
    
    // Auto-load pages on component creation
    Component.onCompleted: {
        // Initialize database
        if (DataStore) {
            DataStore.initialize()
        }

        root._persistedExpandedStateByNodeKey = loadPersistedExpandedState()
        
        if (!loadPagesFromStorage()) {
            createDefaultPages()
        }
        emitPagesChangedSafe()
        root._componentReady = true
    }

    function sharedUserProfileForNode(nodeId) {
        void root._sharedUserProfileRevision
        return DataStore.sharedUserProfile((nodeId || "").replace(/^shared-user(-out)?:/, ""))
    }

    Connections {
        target: DataStore

        function onSharedUsersChanged() {
            root._sharedUserProfileRevision++
        }

        function onDatabasePathChanged() {
            if (!root._componentReady) return
            loadPagesDebounceTimer.stop()
            viewportRestoreTimer.stop()
            viewportGuardTimer.stop()
            cancelInlineEdit()
            root.selectedPageId = ""
            setSelectionKeys([])
            root._selectionAnchorIndex = -1
            root._suppressNextStoragePageReloads = 0
            root._storageReloadDeferred = false
            root._lastTreeSnapshotKey = ""
            root._pendingViewportContentY = -1
            root._lastStableContentY = 0
            root._viewportGuardActive = false
            clearPendingViewportRestore()
            pageModel.clear()
            setCurrentListRow(-1)
            root._persistedExpandedStateByNodeKey = loadPersistedExpandedState()
            loadPagesFromStorage()
            emitPagesChangedSafe()
        }

        function onPagesChanged() {
            uiDebugPageTree("DataStore.onPagesChanged")
            root.verifyPendingDragMove("pagesChanged")
            if (root._suppressNextStoragePageReloads > 0) {
                root._suppressNextStoragePageReloads--
                refreshTreeDerivedState()
                emitPagesChangedSafe()
                return
            }
            if (DataStore && DataStore.schemaVersion < 0) {
                loadPagesFromStorage()
                emitPagesChangedSafe()
                return
            }
            requestStorageReload("pagesChanged")
        }

        function onWorkspaceDocumentsChanged() { requestStorageReload("workspaceDocumentsChanged") }
        function onLocalLinksChanged() { requestStorageReload("localLinksChanged") }

        function onNotebooksChanged() {
            uiDebugPageTree("DataStore.onNotebooksChanged")
            if (DataStore && DataStore.schemaVersion < 0) {
                loadPagesFromStorage()
                emitPagesChangedSafe()
                return
            }
            requestStorageReload("notebooksChanged")
        }
    }
    
    // UUID generator
    function generateUuid() {
        function s4() {
            return Math.floor((1 + Math.random()) * 0x10000).toString(16).substring(1)
        }
        return s4() + s4() + '-' + s4() + '-' + s4() + '-' + s4() + '-' + s4() + s4() + s4()
    }
    
    function createPage(parentId, options) {
        if (isBuiltInPageId(parentId)) return ""
        return createPageWithNotebook(parentId, "", options)
    }

    function findNotebookIdByName(name) {
        if (!DataStore || !DataStore.getAllNotebooks || !name || name === "") return ""
        const notebooks = DataStore.getAllNotebooks()
        const needle = (name + "").trim().toLowerCase()
        for (let i = 0; i < notebooks.length; i++) {
            const notebook = notebooks[i]
            const notebookMap = notebook && notebook.toMap ? notebook.toMap() : notebook
            const notebookName = notebookMap && notebookMap.name ? (notebookMap.name + "").trim().toLowerCase() : ""
            if (notebookName === needle) {
                return notebookMap.notebookId || ""
            }
        }
        return ""
    }

    function ensureNotebookNamed(name) {
        const existingId = findNotebookIdByName(name)
        if (existingId && existingId !== "") return existingId
        if (!DataStore || !DataStore.createNotebook) return ""
        const notebookId = DataStore.createNotebook(name)
        if (notebookId && notebookId !== "") {
            loadPagesFromStorage()
            emitPagesChangedSafe()
        }
        return notebookId || ""
    }

    function templatePages() {
        const notebookId = findNotebookIdByName(root.templatesNotebookName)
        if (!notebookId || notebookId === "" || !DataStore || !DataStore.getPagesForNotebook) return []
        return (DataStore.getPagesForNotebook(notebookId) || []).filter(page => !page.isBuiltIn)
    }

    function createPageFromTemplate(parentId, notebookId, templatePageId, options) {
        if (!root.databaseActive || !DataStore || !DataStore.createPageFromTemplate) return ""
        if (!templatePageId || templatePageId === "") return ""

        const templatePage = DataStore.getPage ? DataStore.getPage(templatePageId) : null
        const baseOptions = options || {}
        const resolvedOptions = Object.assign({}, baseOptions)
        if ((!resolvedOptions.initialTitle || resolvedOptions.initialTitle === "") && templatePage && templatePage.title) {
            resolvedOptions.initialTitle = templatePage.title
        }
        resolvedOptions.templatePageId = templatePageId
        // Instantiating a template fills in its %macros; copying one verbatim opts out.
        resolvedOptions.expandTemplateMacros = !("expandTemplateMacros" in baseOptions) || !!baseOptions.expandTemplateMacros
        return createPageWithNotebook(parentId, notebookId, resolvedOptions)
    }

    function createTemplateFromPage(pageId) {
        if (!pageId || pageId === "") return ""
        const templateNotebookId = ensureNotebookNamed(root.templatesNotebookName)
        if (!templateNotebookId || templateNotebookId === "") return ""
        return createPageFromTemplate("", templateNotebookId, pageId, {
            selectAfterCreate: false,
            expandTemplateMacros: false
        })
    }

    function beginCreateSubpageFromTemplate(parentPageId) {
        if (!parentPageId || parentPageId === "") return
        root._pendingTemplateParentPageId = parentPageId
        templatePagePicker.pages = templatePages()
        templatePagePicker.open()
    }

    function createPageWithNotebook(parentId, notebookId, options) {
        if (!root.databaseActive) return ""
        const requestedTitle = options && ("initialTitle" in options) && (options.initialTitle || "").trim() !== ""
            ? options.initialTitle
            : Placeholders.untitledPage
        let id = ""
        let depth = 0
        let insertIndex = pageModel.count
        let resolvedNotebookId = notebookId || ""
        const selectAfterCreate = options && ("selectAfterCreate" in options)
            ? !!options.selectAfterCreate
            : GeneralPreferences.jumpToNewPageOnCreate
        const viewportSnapshot = !selectAfterCreate ? snapshotPageListViewport() : null
        if (!selectAfterCreate && viewportSnapshot && viewportSnapshot.valid) {
            root._pendingViewportContentY = viewportSnapshot.contentY
        }

        function normalizedSortMode() {
            if (root.sortMode === "updatedAt") return "updatedAt"
            if (root.sortMode === "createdAt") return "createdAt"
            return "alphabetical"
        }

        function compareAlpha(a, b) {
            const byTitle = pageModel.compareTitles((a.title || "") + "", (b.title || "") + "")
            if (byTitle !== 0) return byTitle
            const aId = (a.pageId || "") + ""
            const bId = (b.pageId || "") + ""
            return aId.localeCompare(bId)
        }

        function compareTimestampDesc(field, a, b) {
            const aTs = (a && a[field]) ? (a[field] + "") : ""
            const bTs = (b && b[field]) ? (b[field] + "") : ""
            const byTs = bTs.localeCompare(aTs)
            if (byTs !== 0) return byTs
            return compareAlpha(a, b)
        }

        function comparePagesForTree(a, b) {
            const mode = normalizedSortMode()
            if (mode === "updatedAt") return compareTimestampDesc("updatedAt", a, b)
            if (mode === "createdAt") return compareTimestampDesc("createdAt", a, b)
            return compareAlpha(a, b)
        }

        function subtreeEndIndex(startIndex) {
            if (startIndex < 0 || startIndex >= pageModel.count) return startIndex + 1
            const row = pageModel.get(startIndex)
            if (!row) return startIndex + 1
            let end = startIndex + 1
            while (end < pageModel.count) {
                const next = pageModel.get(end)
                if (!next || next.depth <= row.depth) break
                end++
            }
            return end
        }

        function sortedInsertIndexForPage(newPage) {
            const targetDepth = newPage.depth || 0
            const targetParentId = newPage.parentId || ""
            const targetNotebookId = newPage.notebookId || ""
            let cursorAfterSiblings = -1

            for (let i = 0; i < pageModel.count; i++) {
                const row = pageModel.get(i)
                if (!row || row.kind !== "page") continue
                if ((row.depth || 0) !== targetDepth) continue
                if ((row.parentId || "") !== targetParentId) continue
                if ((row.notebookId || "") !== targetNotebookId) continue

                if (comparePagesForTree(newPage, row) < 0) {
                    return i
                }
                cursorAfterSiblings = subtreeEndIndex(i)
                i = cursorAfterSiblings - 1
            }

            if (cursorAfterSiblings >= 0) {
                return cursorAfterSiblings
            }
            if (targetParentId !== "") {
                const parentIdx = indexOfPageId(targetParentId)
                return parentIdx >= 0 ? (parentIdx + 1) : pageModel.count
            }
            if (targetNotebookId !== "") {
                const nbIndex = indexOfNotebookId(targetNotebookId)
                return nbIndex >= 0 ? (nbIndex + 1) : pageModel.count
            }
            const firstNotebook = indexOfFirstNotebookRow()
            return firstNotebook >= 0 ? firstNotebook : pageModel.count
        }

        // Calculate depth and notebook based on parent page (if any).
        if (parentId && parentId !== "") {
            for (let i = 0; i < pageModel.count; i++) {
                let row = pageModel.get(i)
                if (row && row.kind === "page" && row.pageId === parentId) {
                    resolvedNotebookId = row.notebookId || ""
                    depth = row.depth + 1
                    break
                }
            }
        } else if (resolvedNotebookId !== "") {
            depth = 1
        }

        let persisted = null
        if (DataStore && DataStore.createPage) {
            root._suppressNextStoragePageReloads++
            if (options && options.templatePageId && options.templatePageId !== "" && DataStore.createPageFromTemplate) {
                id = DataStore.createPageFromTemplate(
                    options.templatePageId,
                    requestedTitle,
                    parentId || "",
                    resolvedNotebookId,
                    depth,
                    insertIndex,
                    !!options.expandTemplateMacros
                )
            } else {
                id = DataStore.createPage(requestedTitle, parentId || "", resolvedNotebookId, depth, insertIndex)
            }
            if (!id || id === "") {
                if (root._suppressNextStoragePageReloads > 0) {
                    root._suppressNextStoragePageReloads--
                }
                return ""
            }
            persisted = DataStore.getPage ? DataStore.getPage(id) : null
        } else {
            id = generateUuid()
        }

        const actualTitle = persisted && persisted.title ? persisted.title : requestedTitle
        const actualIcon = persisted && persisted.icon ? persisted.icon : "📄"

        const persistedNotebookId = persisted && persisted.notebookId ? persisted.notebookId : resolvedNotebookId
        if (hasOutgoingNotebookShare(persistedNotebookId)) {
            loadPagesFromStorage()
        } else {
            const newPage = {
                pageId: id,
                notebookId: resolvedNotebookId,
                title: actualTitle,
                icon: actualIcon,
                parentId: parentId || "",
                depth: depth,
                sortOrder: insertIndex,
                createdAt: persisted && persisted.createdAt ? persisted.createdAt : "",
                updatedAt: persisted && persisted.updatedAt ? persisted.updatedAt : ""
            }
            insertIndex = sortedInsertIndexForPage(newPage)

            const existingIndex = indexOfPageId(id)
            if (existingIndex < 0) {
                pageModel.insert(insertIndex, {
                    kind: "page",
                    pageId: id,
                    notebookId: resolvedNotebookId,
                    title: actualTitle,
                    icon: actualIcon,
                    parentId: parentId || "",
                    expanded: true,
                    depth: depth,
                    sortOrder: insertIndex,
                    createdAt: newPage.createdAt,
                    updatedAt: newPage.updatedAt,
                    hasChildren: false,
                    rowVisible: true
                })
            } else {
                insertIndex = existingIndex
                pageModel.setProperty(existingIndex, "title", actualTitle)
                pageModel.setProperty(existingIndex, "icon", actualIcon)
            }
            refreshTreeDerivedState()
        }

        // Save to storage when incremental create API is unavailable.
        if (!(DataStore && DataStore.createPage)) {
            savePagesToStorage({ preserveViewport: !selectAfterCreate })
        }
        emitPagesChangedSafe()

        if (selectAfterCreate) {
            root.selectedPageId = id
            const createdIndex = indexOfPageId(id)
            if (createdIndex >= 0) {
                setSingleSelectionAtIndex(createdIndex)
                setCurrentListRow(createdIndex)
            }
            pageSelected(id, actualTitle)
            createdPageSelected(id)
        }
        return id
    }
    
    // Get all pages as a list (for mobile and linking)
    function getAllPages() {
        let pages = []
        for (let i = 0; i < pageModel.count; i++) {
            let p = pageModel.get(i)
            if (!p || p.kind !== "page") continue
            pages.push({
                pageId: p.pageId,
                notebookId: p.isIncomingSharedPage ? (p.storageNotebookId || "") : (p.notebookId || ""),
                title: p.title,
                icon: p.icon || "📄",
                depth: p.isIncomingSharedPage ? (p.storageDepth || 0) : p.depth,
                parentId: p.isIncomingSharedPage ? (p.storageParentId || "") : p.parentId,
                sortOrder: p.sortOrder || 0
            })
        }
        return pages.concat(storagePagesHiddenBySharedOnly())
    }

    // Shared-only mode drops local pages from the model, but storage writes (saveAllPages deletes
    // any page it is not given) and tree moves still need them, so read them back from storage.
    function storagePagesHiddenBySharedOnly() {
        if (!pageModel.sharedOnly || !DataStore || DataStore.schemaVersion < 0) return []
        return DataStore.getAllPages().concat(DataStore.filePages())
            .filter(p => !p.isIncomingSharedPage)
            .map(p => ({
                pageId: p.pageId,
                notebookId: p.notebookId || "",
                title: p.title,
                icon: p.icon || "📄",
                depth: p.depth || 0,
                parentId: p.parentId || "",
                sortOrder: p.sortOrder || 0
            }))
    }
    
    // Update page title
    function updatePageTitle(pageId, newTitle) {
        const viewportSnapshot = snapshotPageListViewport()
        if (viewportSnapshot && viewportSnapshot.valid) {
            root._pendingViewportContentY = viewportSnapshot.contentY
            debugLogPageTreeViewport("rename:capture", { pageId: pageId, snapshotY: viewportSnapshot.contentY, title: newTitle })
            debugLogPageTreeStructure("rename:target", {
                row: debugRowSummaryByPageId(pageId),
                visibleRows: debugVisibleRowCount()
            })
        }
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "page" && row.pageId === pageId) {
                if (DataStore && DataStore.renamePage) {
                    if (!DataStore.renamePage(pageId, newTitle)) return false
                    pageModel.setProperty(i, "title", newTitle)
                } else {
                    pageModel.setProperty(i, "title", newTitle)
                    savePagesToStorage({
                        preserveViewport: true,
                        viewportSnapshot: viewportSnapshot
                    })
                }
                emitPagesChangedSafe()
                return true
            }
        }
        return false
    }

    // Update only the visible tree row title without persisting or re-sorting.
    function updatePageTitlePreview(pageId, newTitle) {
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && (row.kind === "page" || row.kind === "shared-out-page") && row.pageId === pageId) {
                pageModel.setProperty(i, "title", newTitle)
            }
        }
    }

    function updatePageIconPreview(pageId, icon) {
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && (row.kind === "page" || row.kind === "shared-out-page") && row.pageId === pageId) {
                pageModel.setProperty(i, "icon", icon && icon !== "" ? icon : "📄")
            }
        }
    }

    function cursorTitleSuffixForPage(pageId) {
        if (!pageId || pageId === "" || !remoteCursors || remoteCursors.length === 0) {
            return ""
        }

        let matches = []
        for (let i = 0; i < remoteCursors.length; i++) {
            const c = remoteCursors[i] || {}
            if ((c.pageId || "") !== pageId) continue
            if ((c.blockIndex === undefined || c.blockIndex < 0) &&
                (c.cursorPos === undefined || c.cursorPos < 0)) {
                continue
            }
            matches.push(c)
        }

        if (matches.length === 0) return ""
        //: Suffix after a page title when other users' cursors are on the page
        if (matches.length > 1) return qsTr(" (%Ln cursors)", "", matches.length)
        //: Suffix after a page title when another user's cursor is on the page
        return qsTr(" (cursor)")
    }

    function remoteTitlePreviewForPage(pageId) {
        if (!pageId || pageId === "" || !remoteCursors || remoteCursors.length === 0) {
            return ""
        }
        for (let i = 0; i < remoteCursors.length; i++) {
            const c = remoteCursors[i] || {}
            if ((c.pageId || "") !== pageId) continue
            const preview = c.titlePreview || ""
            if (preview !== "") {
                if (debugSyncUi) {
                    console.log("SYNCUI: PageTree remoteTitlePreview pageId=", pageId,
                                "deviceId=", (c.deviceId || ""),
                                "preview=", preview)
                }
                return preview
            }
        }
        return ""
    }

    // Pages and notebooks may hold a stored placeholder; section rows are labelled by the model.
    function rowDisplayTitle(kind, title) {
        if (kind === "page" || kind === "shared-out-page") return Placeholders.pageTitle(title)
        if (kind === "notebook" || kind === "shared-out-notebook") return Placeholders.notebookName(title)
        return title
    }

    function titleWithCursorSuffix(pageId, title) {
        const displayTitle = remoteTitlePreviewForPage(pageId) || (title || "")
        return displayTitle + cursorTitleSuffixForPage(pageId)
    }
    
    // Delete a page and its children
    function deletePage(pageId) {
        deletePageWithOptions(pageId, null)
    }

    function deletePageWithOptions(pageId, options) {
        if (isBuiltInPageId(pageId)) return
        const preserveViewport = !(options && ("preserveViewport" in options)) || !!options.preserveViewport
        const viewportSnapshot = preserveViewport
            ? ((options && options.viewportSnapshot && options.viewportSnapshot.valid)
                ? options.viewportSnapshot
                : snapshotPageListViewport())
            : null
        const selectedPageDeleted = (root.selectedPageId || "") === (pageId || "")
        if (viewportSnapshot && viewportSnapshot.valid) {
            root._pendingViewportContentY = viewportSnapshot.contentY
            debugLogPageTreeViewport("delete:capture", { pageId: pageId, snapshotY: viewportSnapshot.contentY })
            debugLogPageTreeStructure("delete:target", {
                row: debugRowSummaryByPageId(pageId),
                visibleRows: debugVisibleRowCount(),
                selectedMatchesTarget: root.selectedPageId === pageId
            })
        }

        // Find all pages to delete (the page and its descendants)
        let toDelete = []
        let pageDepth = -1
        let foundPage = false
        
        for (let i = 0; i < pageModel.count; i++) {
            let page = pageModel.get(i)
            if (page && page.kind === "page" && page.pageId === pageId) {
                foundPage = true
                pageDepth = page.depth
                toDelete.push(i)
            } else if (foundPage && page.depth > pageDepth) {
                // This is a child of the deleted page
                toDelete.push(i)
            } else if (foundPage && page.depth <= pageDepth) {
                // We've passed all children
                break
            }
        }
        
        // Delete from end to start to maintain indices
        const firstRemovedIndex = toDelete.length > 0 ? toDelete[0] : -1
        for (let i = toDelete.length - 1; i >= 0; i--) {
            pageModel.remove(toDelete[i])
        }
        refreshTreeDerivedState()
        if (selectedPageDeleted) {
            selectReplacementPageAfterDelete(firstRemovedIndex)
        }
        debugLogPageTreeViewport("delete:afterRemove", { pageId: pageId, removedCount: toDelete.length })
        
        savePagesToStorage({
            preserveViewport: preserveViewport,
            viewportSnapshot: viewportSnapshot
        })
        debugLogPageTreeViewport("delete:afterSave", { pageId: pageId })
        emitPagesChangedSafe()
    }
    
    // Storage functions - using SQLite via DataStore
    function savePagesToStorage(options) {
        if (!DataStore || DataStore.schemaVersion < 0) return
        const preserveViewport = options && ("preserveViewport" in options)
            ? !!options.preserveViewport
            : true
        let viewportSnapshot = options && options.viewportSnapshot && options.viewportSnapshot.valid
            ? options.viewportSnapshot
            : null
        if (preserveViewport) {
            if (!viewportSnapshot) {
                viewportSnapshot = snapshotPageListViewport()
            }
            if (viewportSnapshot && viewportSnapshot.valid) {
                root._pendingViewportContentY = viewportSnapshot.contentY
                debugLogPageTreeViewport("save:capture", { snapshotY: viewportSnapshot.contentY })
            }
        }
        let pages = getAllPages()
        DataStore.saveAllPages(pages)
        if (preserveViewport) {
            restorePageListViewport(viewportSnapshot)
            debugLogPageTreeViewport("save:restoreQueued", { snapshotY: viewportSnapshot ? viewportSnapshot.contentY : -1 })
        }
    }

    function treeSnapshotKey(pages, notebooks, includeSortTimestamps) {
        const pageTokens = []
        for (let i = 0; i < pages.length; i++) {
            const p = pages[i] || {}
            const parts = [
                p.pageId || "",
                p.notebookId || "",
                p.parentId || "",
                p.title || "",
                p.icon || "",
                String(p.sortOrder || 0),
                p.isShared ? "shared" : "local",
                p.isIncomingSharedPage ? "incoming" : "workspace",
                p.shareState || "",
                p.shareOwnerContactId || "",
                p.shareOwnerName || "",
                p.sourcePageId || "",
                p.shareSourceNotebookId || "",
                p.shareSourceNotebookName || "",
                p.shareSourceParentPageId || ""
            ]
            if (includeSortTimestamps) {
                parts.push(p.updatedAt || "")
                parts.push(p.createdAt || "")
            }
            pageTokens.push(parts.join("\u001f"))
        }
        pageTokens.sort()

        const notebookTokens = []
        for (let i = 0; i < notebooks.length; i++) {
            const n = notebooks[i] || {}
            const parts = [
                n.notebookId || "",
                n.name || ""
            ]
            if (includeSortTimestamps) {
                parts.push(n.updatedAt || "")
                parts.push(n.createdAt || "")
            }
            notebookTokens.push(parts.join("\u001f"))
        }
        notebookTokens.sort()

        return pageTokens.join("\u001e") + "\u001d" + notebookTokens.join("\u001e")
    }

    function snapshotExpandedState() {
        const stateByNodeKey = {}
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (!row) continue
            const nodeKey = nodeKeyForRow(row)
            if (nodeKey === "") continue
            stateByNodeKey[nodeKey] = !!row.expanded
        }
        return stateByNodeKey
    }

    function expansionStateScopeKey() {
        if (root.expansionStateScope && root.expansionStateScope !== "") return root.expansionStateScope
        if (DataStore && DataStore.databasePath) return DataStore.databasePath
        return "default"
    }

    function loadPersistedExpandedState() {
        if (!DataStore || !DataStore.pageTreeExpansionState) return {}
        const raw = DataStore.pageTreeExpansionState(expansionStateScopeKey())
        if (!raw) return {}
        const normalized = {}
        for (const key in raw) {
            if (!key || key === "") continue
            normalized[key] = !!raw[key]
        }
        return normalized
    }

    function persistExpandedState(stateByNodeKey) {
        if (!DataStore || !DataStore.setPageTreeExpansionState) return
        const normalized = {}
        const source = stateByNodeKey || {}
        for (const key in source) {
            if (!key || key === "") continue
            normalized[key] = !!source[key]
        }
        DataStore.setPageTreeExpansionState(expansionStateScopeKey(), normalized)
        root._persistedExpandedStateByNodeKey = normalized
    }

    function restoreExpandedState(stateByNodeKey) {
        if (!stateByNodeKey) return
        let changedCount = 0
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (!row) continue
            const nodeKey = nodeKeyForRow(row)
            if (nodeKey === "" || !(nodeKey in stateByNodeKey)) continue
            const nextExpanded = !!stateByNodeKey[nodeKey]
            if (!!row.expanded === nextExpanded) continue
            pageModel.setProperty(i, "expanded", nextExpanded)
            changedCount++
        }
        if (debugSyncUi && changedCount > 0) {
            debugLogPageTreeStructure("restoreExpandedState", {
                changedRows: changedCount,
                sample: debugVisibleRowsSample(10)
            })
        }
        refreshTreeDerivedState()
    }

    function maxPageListContentY() {
        if (!pageList) return 0
        return minPageListContentY() + Math.max(0, pageList.contentHeight - pageList.height)
    }

    function minPageListContentY() {
        if (!pageList) return 0
        return pageList.originY !== undefined ? pageList.originY : 0
    }

    function clampPageListContentY(y) {
        const minY = minPageListContentY()
        const maxY = maxPageListContentY()
        return Math.max(minY, Math.min(y, maxY))
    }

    function rememberStableViewportMetrics() {
        if (!pageList) return
        const minY = minPageListContentY()
        const maxY = maxPageListContentY()
        if (pageList.contentHeight < pageList.height) return
        if (pageList.contentY < minY - 0.5) return
        if (pageList.contentY > maxY + 0.5) return
        if (root._lastStableContentHeight > 0
                && pageList.contentHeight < root._lastStableContentHeight * 0.5) return
        root._lastStableContentHeight = pageList.contentHeight
        root._lastStableContentY = pageList.contentY
    }

    function hasTransientViewportGeometry() {
        if (!pageList || !root.visible) return false
        if (root._lastStableContentHeight <= 0) return false
        if (pageList.contentHeight >= root._lastStableContentHeight * 0.5) return false
        if (pageList.contentHeight >= pageList.height + 200) return false
        return true
    }

    function debugLogPageTreeViewport(label, extra) {
        if (!debugSyncUi) return
        if (label === "scheduleClamp"
            || label === "clamp:skipTransientGeometry"
            || label === "clamp:skipGuardedNegativeY"
            || label === "clamp") return
        let extraText = ""
        const extraPayload = extra || {}
        for (const key in extraPayload) {
            extraText += " " + key + "=" + extraPayload[key]
        }
        const treeName = root.objectName && root.objectName !== "" ? root.objectName : "<unnamed>"
        const dedupeKey = [
            label,
            treeName,
            Math.round(pageList ? pageList.contentY : -1),
            Math.round(pageList ? pageList.contentHeight : -1),
            Math.round(pageList ? pageList.height : -1),
            Math.round(maxPageListContentY()),
            pageList ? currentListRow() : -1,
            root._pendingViewportContentY,
            root._viewportGuardActive,
            extraText
        ].join("|")
        if (dedupeKey === root._lastViewportLogKey) return
        root._lastViewportLogKey = dedupeKey
        console.log("SYNCUI: PageTreeViewport", label,
                    "tree=", treeName,
                    "visible=", root.visible,
                    "collapsed=", root.collapsed,
                    "rootWidth=", root.width,
                    "rootHeight=", root.height,
                    "contentY=", pageList ? pageList.contentY : -1,
                    "contentHeight=", pageList ? pageList.contentHeight : -1,
                    "height=", pageList ? pageList.height : -1,
                    "maxY=", maxPageListContentY(),
                    "pending=", root._pendingViewportContentY,
                    "guard=", root._viewportGuardActive,
                    "currentIndex=", pageList ? currentListRow() : -1,
                    "pageCount=", pageModel ? pageModel.count : -1,
                    extraText)
    }

    function debugVisibleRowCount() {
        let count = 0
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.rowVisible) count++
        }
        return count
    }

    function debugRowSummaryByPageId(pageId) {
        const idx = indexOfPageId(pageId)
        if (idx < 0) return "missing"
        return debugRowSummaryByIndex(idx)
    }

    function debugRowSummaryByIndex(idx) {
        if (idx < 0 || idx >= pageModel.count) return "missing"
        const row = pageModel.get(idx)
        if (!row) return "missing"
        return "idx=" + idx
            + " kind=" + (row.kind || "page")
            + " depth=" + (row.depth || 0)
            + " visible=" + (!!row.rowVisible)
            + " expanded=" + (!!row.expanded)
            + " parentId=" + (row.parentId || "")
            + " title=" + ((row.title || "").slice(0, 24))
    }

    function debugRealizedDelegateSample(limit) {
        if (!pageList || !pageList.contentItem || !pageList.contentItem.children) return ""
        const maxItems = limit || 8
        const parts = []
        const children = pageList.contentItem.children
        for (let i = 0; i < children.length && parts.length < maxItems; i++) {
            const child = children[i]
            if (!child || !child.objectName || child.objectName.indexOf("pageTreeRow_") !== 0) continue
            const indexText = child.objectName.slice("pageTreeRow_".length)
            const idx = parseInt(indexText, 10)
            const row = Number.isNaN(idx) ? null : pageModel.get(idx)
            parts.push(
                child.objectName
                + ":y" + Math.round(child.y)
                + ":h" + Math.round(child.height)
                + ":v" + (!!child.visible)
                + ":rowV" + (row ? !!row.rowVisible : false)
                + ":" + (row ? (row.title || "").slice(0, 18) : "")
            )
        }
        return parts.join(" | ")
    }

    function debugLogPageTreeStructure(label, extra) {
        if (!debugSyncUi) return
        let extraText = ""
        const extraPayload = extra || {}
        for (const key in extraPayload) {
            extraText += " " + key + "=" + extraPayload[key]
        }
        const treeName = root.objectName && root.objectName !== "" ? root.objectName : "<unnamed>"
        console.log("SYNCUI: PageTreeStructure", label,
                    "tree=", treeName,
                    "visible=", root.visible,
                    "sortMode=", root.sortMode,
                    "selectedPageId=", root.selectedPageId || "",
                    "currentIndex=", pageList ? currentListRow() : -1,
                    "pageCount=", pageModel ? pageModel.count : -1,
                    extraText)
    }

    function debugVisibleRowsSample(limit) {
        const maxItems = limit || 12
        const parts = []
        let seen = 0
        for (let i = 0; i < pageModel.count && seen < maxItems; i++) {
            const row = pageModel.get(i)
            if (!row) continue
            parts.push(
                "#" + i
                + ":" + (row.kind || "page")
                + ":d" + (row.depth || 0)
                + ":v" + (!!row.rowVisible)
                + ":e" + (!!row.expanded)
                + ":" + ((row.title || "").slice(0, 24))
            )
            seen++
        }
        return parts.join(" | ")
    }

    function debugExpansionSummary() {
        let expandable = 0
        let expanded = 0
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (!row) continue
            if (!hasChildrenAtIndex(i)) continue
            expandable++
            if (row.expanded) expanded++
        }
        return { expandable: expandable, expanded: expanded }
    }

    function logSignificantContentHeightChange() {
        if (!debugSyncUi || !pageList) return
        const current = pageList.contentHeight
        const last = root._lastLoggedContentHeight
        root._lastLoggedContentHeight = current
        if (last < 0) return
        const delta = Math.abs(current - last)
        const collapsedHeavily = root._lastStableContentHeight > 0 && current < root._lastStableContentHeight * 0.5
        if (delta < 400 && !collapsedHeavily) return
        debugLogPageTreeStructure("contentHeightChanged", {
            contentHeight: current,
            lastContentHeight: last,
            stableContentHeight: root._lastStableContentHeight,
            contentY: pageList.contentY,
            childrenRectHeight: pageList.contentItem ? pageList.contentItem.childrenRect.height : -1,
            count: pageList.count !== undefined ? pageList.count : -1,
            selectedRow: debugRowSummaryByPageId(root.selectedPageId || ""),
            currentRow: debugRowSummaryByIndex(currentListRow()),
            realized: collapsedHeavily ? debugRealizedDelegateSample(8) : ""
        })
    }

    function handleSuspectContentHeightCollapse() {
        if (!pageList) return
        if (!hasTransientViewportGeometry()) return
        if (!pageList.forceLayout) return
        if (debugSyncUi) {
            debugLogPageTreeStructure("forceLayoutOnTransientCollapse", {
                contentHeight: pageList.contentHeight,
                stableContentHeight: root._lastStableContentHeight,
                childrenRectHeight: pageList.contentItem ? pageList.contentItem.childrenRect.height : -1,
                contentY: pageList.contentY,
                selectedRow: debugRowSummaryByPageId(root.selectedPageId || ""),
                currentRow: debugRowSummaryByIndex(currentListRow()),
                realized: debugRealizedDelegateSample(8)
            })
        }
        pageList.forceLayout()
        scheduleLater(() => {
            if (pageList && pageList.forceLayout) pageList.forceLayout()
        })
    }

    function logCurrentIndexChange() {
        if (!debugSyncUi || !pageList) return
        debugLogPageTreeStructure("currentIndexChanged", {
            contentY: pageList.contentY,
            contentHeight: pageList.contentHeight
        })
    }

    function nearestVisiblePageIndex(preferredIndex) {
        if (pageModel.count <= 0) return -1
        const start = Math.max(0, Math.min(preferredIndex, pageModel.count - 1))
        for (let i = start; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "page" && rowVisible(i)) return i
        }
        for (let i = start - 1; i >= 0; i--) {
            const row = pageModel.get(i)
            if (row && row.kind === "page" && rowVisible(i)) return i
        }
        return -1
    }

    function selectReplacementPageAfterDelete(preferredIndex) {
        const idx = nearestVisiblePageIndex(preferredIndex)
        if (idx < 0) {
            root.selectedPageId = ""
            setSelectionKeys([])
            root._selectionAnchorIndex = -1
            if (pageList) setCurrentListRow(-1)
            return
        }
        const row = pageModel.get(idx)
        if (!row || row.kind !== "page") return
        root.selectedPageId = row.pageId || ""
        setSingleSelectionAtIndex(idx)
        if (pageList) setCurrentListRow(idx)
        pageSelected(row.pageId || "", row.title || "")
    }

    function clampPageListViewport() {
        if (!pageList) return
        if (root._pendingViewportSnapshot && root._pendingViewportSnapshot.valid) {
            debugLogPageTreeViewport("clamp:skipPendingRestore")
            return
        }
        if (hasTransientViewportGeometry()) {
            debugLogPageTreeViewport("clamp:skipTransientGeometry", {
                stableContentHeight: root._lastStableContentHeight,
                stableContentY: root._lastStableContentY
            })
            return
        }
        if (root._viewportGuardActive && pageList.contentY < minPageListContentY() - 0.5) {
            debugLogPageTreeViewport("clamp:skipGuardedNegativeY", {
                stableContentY: root._lastStableContentY
            })
            return
        }
        const maxY = maxPageListContentY()
        const hoverOverscroll = pageList.contentY - maxY
        if (!pageList.activeFocus
                && currentListRow() < 0
                && pageTreeHoverHandler.hovered
                && hoverOverscroll > 0.5
                && hoverOverscroll <= 64) {
            debugLogPageTreeViewport("clamp:skipHoverOverscroll", {
                overscroll: hoverOverscroll,
                maxY: maxY
            })
            return
        }
        const targetY = clampPageListContentY(pageList.contentY)
        if (Math.abs(targetY - pageList.contentY) <= 0.5) return
        debugLogPageTreeViewport("clamp", { targetY: targetY })
        pageList["contentY"] = targetY
    }

    function schedulePageListViewportClamp() {
        if (!pageList) return
        if (root._pendingViewportSnapshot && root._pendingViewportSnapshot.valid) {
            debugLogPageTreeViewport("scheduleClamp:skipPendingRestore")
            return
        }
        if (root._viewportClampScheduled) return
        root._viewportClampScheduled = true
        viewportClampTimer.restart()
    }

    function snapshotPageListViewport() {
        if (!pageList) return { valid: false }
        const y = clampPageListContentY(pageList.contentY)
        debugLogPageTreeViewport("snapshot", { snapshotY: y })
        return { valid: true, contentY: y }
    }

    function clearPendingViewportRestore() {
        root._pendingViewportSnapshot = null
        root._pendingViewportRestoreAttempt = 0
    }

    function armViewportGuard() {
        root._viewportGuardActive = true
        viewportGuardTimer.restart()
    }

    function schedulePendingViewportRestore() {
        if (!root._pendingViewportSnapshot || !root._pendingViewportSnapshot.valid) return
        viewportRestoreTimer.restart()
    }

    function applyPendingViewportRestore() {
        const viewportSnapshot = root._pendingViewportSnapshot
        if (!pageList || !viewportSnapshot || !viewportSnapshot.valid) {
            clearPendingViewportRestore()
            return
        }

        const maxY = maxPageListContentY()
        const desiredY = viewportSnapshot.contentY
        const allowClampToMax = maxY >= desiredY - 0.5 || root._pendingViewportRestoreAttempt >= 40

        if (!allowClampToMax || hasTransientViewportGeometry()) {
            debugLogPageTreeViewport("restore:defer", {
                snapshotY: desiredY,
                attempt: root._pendingViewportRestoreAttempt,
                maxY: maxY,
                transientGeometry: hasTransientViewportGeometry()
            })
            root._pendingViewportRestoreAttempt++
            schedulePendingViewportRestore()
            return
        }

        const targetY = clampPageListContentY(desiredY)
        if (Math.abs(targetY - pageList.contentY) > 0.5) {
            debugLogPageTreeViewport("restore:apply", {
                snapshotY: desiredY,
                targetY: targetY,
                attempt: root._pendingViewportRestoreAttempt
            })
            pageList["contentY"] = targetY
        } else {
            debugLogPageTreeViewport("restore:settled", {
                snapshotY: desiredY,
                targetY: targetY,
                attempt: root._pendingViewportRestoreAttempt
            })
        }

        armViewportGuard()
        if (Math.abs(targetY - pageList.contentY) > 0.5 && root._pendingViewportRestoreAttempt < 40) {
            root._pendingViewportRestoreAttempt++
            schedulePendingViewportRestore()
            return
        }

        clearPendingViewportRestore()
    }

    function restorePageListViewport(viewportSnapshot) {
        if (!pageList || !viewportSnapshot || !viewportSnapshot.valid) return
        debugLogPageTreeViewport("restore:start", { snapshotY: viewportSnapshot.contentY })
        root._pendingViewportSnapshot = viewportSnapshot
        root._pendingViewportRestoreAttempt = 0
        applyPendingViewportRestore()
        schedulePendingViewportRestore()
    }
    
    function loadPagesFromStorage() {
        uiDebugPageTree("loadPagesFromStorage:start")
        if (!DataStore || DataStore.schemaVersion < 0) {
            cancelInlineEdit()
            root.selectedPageId = ""
            setSelectionKeys([])
            root._selectionAnchorIndex = -1
            root._lastTreeSnapshotKey = ""
            root._pendingViewportContentY = -1
            clearPendingViewportRestore()
            pageModel.clear()
            uiDebugPageTree("loadPagesFromStorage:inactiveDatabase")
            return false
        }
        try {
            const profile = root.debugSyncUi
            const t0 = profile ? Date.now() : 0
            debugLogPageTreeViewport("load:start")
            const selectedPageId = root.selectedPageId || ""
            // Typeahead moves focus into its popup; the keyboard row must still survive a reload.
            const preserveKeyboardCurrent = pageList && (pageList.activeFocus || typeaheadPopup.opened)
            const keyboardCurrentKey = preserveKeyboardCurrent ? nodeKeyForIndex(currentListRow()) : ""
            let selectedIndex = -1
            let t1 = 0
            if (profile) t1 = Date.now()
            let pages = DataStore ? DataStore.getAllPages().concat(DataStore.filePages()) : []
            let notebooks = (DataStore && DataStore.getAllNotebooks) ? DataStore.getAllNotebooks() : []
            if (profile) {
                console.log("SYNC_PROFILE: PageTree loadPagesFromStorage getAllPages+getAllNotebooks_ms=", Date.now() - t1)
            }
            const includeSortTimestamps = preserveKeyboardCurrent && (root.sortMode === "updatedAt" || root.sortMode === "createdAt")
            const workspaceRows = root.workspaceTreeRows()
            const outgoingShares = (DataStore && DataStore.getOutgoingShareGrants) ? DataStore.getOutgoingShareGrants() : []
            const snapshotKey = root.treeSnapshotKey(pages || [], notebooks || [], includeSortTimestamps)
                + "|" + JSON.stringify(workspaceRows.map(row => [row.notebookId, row.title, row.depth]))
                + "|" + JSON.stringify(outgoingShares.map(g => [g.kind, g.id, g.contactId, g.displayName]))
            if (snapshotKey !== root._lastTreeSnapshotKey) {
                const expandedState = snapshotExpandedState()
                const mergedExpandedState = {}
                const persistedExpandedState = root._persistedExpandedStateByNodeKey || {}
                for (const key in persistedExpandedState) {
                    mergedExpandedState[key] = !!persistedExpandedState[key]
                }
                for (const key in expandedState) {
                    mergedExpandedState[key] = !!expandedState[key]
                }
                const viewportSnapshot = snapshotPageListViewport()
                if (root._pendingViewportContentY >= 0) {
                    viewportSnapshot.contentY = root._pendingViewportContentY
                    debugLogPageTreeViewport("load:usePending", { snapshotY: viewportSnapshot.contentY })
                    root._pendingViewportContentY = -1
                }
                // Rebuild is not atomic from ListView's perspective: during rename/delete churn
                // the view can briefly report only the first few realized rows. Keep the saved
                // viewport authoritative until contentHeight stabilizes again.
                rebuildModel(pages || [], notebooks || [], mergedExpandedState, workspaceRows, outgoingShares)
                restoreExpandedState(mergedExpandedState)
                persistExpandedState(snapshotExpandedState())
                restorePageListViewport(viewportSnapshot)
                root._lastTreeSnapshotKey = snapshotKey
                if (profile) {
                    console.log("SYNC_PROFILE: PageTree loadPagesFromStorage rebuild_ms=", Date.now() - t0)
                }
                debugLogPageTreeViewport("load:rebuildDone", { snapshotY: viewportSnapshot.contentY })
            } else {
                refreshTreeDerivedState()
                if (profile) {
                    console.log("SYNC_PROFILE: PageTree loadPagesFromStorage refreshOnly_ms=", Date.now() - t0)
                }
                debugLogPageTreeViewport("load:refreshOnly")
            }

            const keyboardIndex = indexOfNodeKey(keyboardCurrentKey)
            if (keyboardIndex >= 0 && rowVisible(keyboardIndex)) {
                if (currentListRow() !== keyboardIndex) setCurrentListRow(keyboardIndex)
            } else if (selectedPageId !== "") {
                selectedIndex = indexOfPageId(selectedPageId)
                if (selectedIndex >= 0 && pageList && currentListRow() !== selectedIndex) {
                    // Do not clear currentIndex during reload; restoring it to the selected page
                    // is part of getting ListView back to a stable geometry after rebuild.
                    setCurrentListRow(selectedIndex)
                }
            } else if (preserveKeyboardCurrent) {
                syncCurrentIndexToSelection()
            }

            const hasAny = (pages && pages.length > 0) || (notebooks && notebooks.length > 0)
            if (!hasAny) {
                cancelInlineEdit()
                root.selectedPageId = ""
                setSelectionKeys([])
                root._selectionAnchorIndex = -1
            } else {
                const filtered = []
                for (let i = 0; i < root.selectedNodeKeys.length; i++) {
                    const key = root.selectedNodeKeys[i] || ""
                    if (key === "") continue
                    const parts = key.split(":")
                    if (parts.length !== 2) continue
                    if (parts[0] === "page" && indexOfPageId(parts[1]) >= 0) filtered.push(key)
                    if (parts[0] === "notebook" && indexOfNotebookId(parts[1]) >= 0) filtered.push(key)
                }
                setSelectionKeys(filtered)
            }
            uiDebugPageTree("loadPagesFromStorage:end", {
                hasAny: hasAny,
                selectedIndex: selectedIndex
            })
            root.verifyPendingDragMove("afterReload")
            return hasAny
        } catch (e) {
            console.log("Error loading pages:", e)
            cancelInlineEdit()
            root.selectedPageId = ""
            setSelectionKeys([])
            root._selectionAnchorIndex = -1
            root._pendingViewportContentY = -1
            clearPendingViewportRestore()
            pageModel.clear()
            uiDebugPageTree("loadPagesFromStorage:error")
        }
        return false
    }

    function rebuildModel(pages, notebooks, expandedStateByNodeKey, workspaceRows, outgoingShares) {
        debugLogPageTreeStructure("rebuild:start", {
            pages: pages ? pages.length : 0,
            notebooks: notebooks ? notebooks.length : 0
        })
        pageModel.rebuild(pages || [], notebooks || [], expandedStateByNodeKey || {}, root.sortMode || "alphabetical",
                          workspaceRows || [], outgoingShares || [])
        debugLogPageTreeStructure("rebuild:done", {
            modelCount: pageModel.count
        })
    }

    function refreshTreeDerivedState() {
        if (!pageModel) return
        pageModel.refreshDerivedState()
        const count = pageModel.count
        let visibleCount = 0
        for (let i = 0; i < count; i++) {
            const row = pageModel.get(i)
            if (row && row.rowVisible) visibleCount++
        }
        if (debugSyncUi && visibleCount !== root._lastLoggedVisibleRowCount) {
            const expansion = debugExpansionSummary()
            debugLogPageTreeStructure("visibleRowsChanged", {
                visibleRows: visibleCount,
                hiddenRows: Math.max(0, count - visibleCount),
                expandableRows: expansion.expandable,
                expandedRows: expansion.expanded,
                sample: debugVisibleRowsSample(10)
            })
            root._lastLoggedVisibleRowCount = visibleCount
        }
    }
    
    function hasChildrenAtIndex(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return false
        const row = pageModel.get(rowIndex)
        if (!row) return false
        if (row.hasChildren !== undefined) return !!row.hasChildren
        const next = (rowIndex + 1 < pageModel.count) ? pageModel.get(rowIndex + 1) : null
        return !!(next && (next.depth || 0) > (row.depth || 0))
    }

    // Determine if a row should be visible based on ancestor expanded state.
    function rowVisible(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return false
        const row = pageModel.get(rowIndex)
        if (!row) return false
        if (row.rowVisible !== undefined) return !!row.rowVisible
        if ((row.depth || 0) <= 0) return true
        const parentIdx = parentIndexForRow(rowIndex)
        if (parentIdx < 0) return true
        const parent = pageModel.get(parentIdx)
        return !!(parent && parent.expanded)
    }

    function toggleExpandedAtIndex(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return
        const row = pageModel.get(rowIndex)
        if (!row) return
        if (!hasChildrenAtIndex(rowIndex)) return
        setExpandedAtIndex(rowIndex, !row.expanded)
    }

    function setExpandedAtIndex(rowIndex, nextExpanded) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return
        const row = pageModel.get(rowIndex)
        if (!row) return
        if (!hasChildrenAtIndex(rowIndex)) return
        const expandedNow = !!row.expanded
        const next = !!nextExpanded
        if (expandedNow === next) return
        const viewport = snapshotExpansionViewport(rowIndex)
        const currentIndex = currentListRow()
        pageList.highlightFollowsCurrentItem = false
        pageModel.setProperty(rowIndex, "expanded", next)
        refreshTreeDerivedState()
        settleExpansionViewport(viewport, currentIndex)
        persistExpandedState(snapshotExpandedState())
    }

    function snapshotExpansionViewport(rowIndex) {
        const viewport = snapshotPageListViewport()
        const item = listItemAtRow(rowIndex)
        if (item) {
            const screenY = item.mapToItem(pageList, 0, 0).y
            if (screenY >= 0 && screenY < pageList.height) {
                viewport.rowIndex = rowIndex
                viewport.screenY = screenY
            }
        }
        return viewport
    }

    function settleExpansionViewport(viewport, currentIndex) {
        pageList.forceLayout()
        setCurrentListRow(currentIndex)
        let targetY = clampPageListContentY(viewport.contentY)
        if (viewport.rowIndex !== undefined) {
            positionListAtRow(viewport.rowIndex, ListView.Contain)
            pageList.forceLayout()
            const item = listItemAtRow(viewport.rowIndex)
            if (item) targetY = pageList.contentY + item.mapToItem(pageList, 0, 0).y - viewport.screenY
        }
        pageList.highlightFollowsCurrentItem = true
        pageList.cancelFlick()
        pageList["contentY"] = targetY
    }

    function setExpandedForAllRows(nextExpanded) {
        const viewport = snapshotPageListViewport()
        const currentIndex = currentListRow()
        pageList.highlightFollowsCurrentItem = false
        let changed = false
        for (let i = 0; i < pageModel.count; i++) {
            if (!hasChildrenAtIndex(i)) continue
            const row = pageModel.get(i)
            if (!row || row.expanded === nextExpanded) continue
            pageModel.setProperty(i, "expanded", nextExpanded)
            changed = true
        }
        if (changed) {
            refreshTreeDerivedState()
            settleExpansionViewport(viewport, currentIndex)
            persistExpandedState(snapshotExpandedState())
        } else {
            pageList.highlightFollowsCurrentItem = true
        }
    }

    function expandedAtIndex(rowIndex) {
        if (rowIndex < 0 || rowIndex >= pageModel.count) return false
        const row = pageModel.get(rowIndex)
        if (!row) return false
        return !!row.expanded
    }

    function hasAnyExpandableRowsWithState(expandedValue) {
        for (let i = 0; i < pageModel.count; i++) {
            if (!hasChildrenAtIndex(i)) continue
            const row = pageModel.get(i)
            if (row && row.expanded === expandedValue) return true
        }
        return false
    }

    function collapseAll() {
        setExpandedForAllRows(false)
    }

    function expandAll() {
        setExpandedForAllRows(true)
    }

    function hasOutgoingNotebookShare(notebookId) {
        if (!notebookId || notebookId === "") return false
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "shared-out-notebook" && row.entry && row.entry.notebookId === notebookId) {
                return true
            }
        }
        return false
    }

    // "Shared by me" page rows stand in for local pages; notebook rows expand via handleGroupTap.
    function activateOutgoingShareRow(kind, pageId, notebookId, title) {
        if (kind !== "shared-out-page") return false
        root.selectedPageId = pageId
        root.pageSelected(pageId, title)
        return true
    }

    function handleRowTap(kind, pageId, notebookId, title) {
        if (activateWorkspaceRow(kind, notebookId)) return
        if (activateOutgoingShareRow(kind, pageId, notebookId, title)) return
        if (kind !== "page") {
            handleGroupTap(kind, notebookId)
            return
        }

        if (root.activateOnSingleTap || root.selectedPageId === pageId) {
            root.selectedPageId = pageId
            root.pageSelected(pageId, title)
            return
        }
        root.selectedPageId = pageId
    }

    function handleNotebookTap(notebookId) {
        const idx = indexOfNotebookId(notebookId)
        if (idx < 0) return
        toggleExpandedAtIndex(idx)
    }

    function handleGroupTap(kind, nodeId) {
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === kind && row.notebookId === nodeId) {
                toggleExpandedAtIndex(i)
                return
            }
        }
    }

    function activateRow(kind, pageId, notebookId, title) {
        if (activateWorkspaceRow(kind, notebookId)) return
        if (activateOutgoingShareRow(kind, pageId, notebookId, title)) return
        if (kind !== "page") {
            handleGroupTap(kind, notebookId)
            return
        }
        root.selectedPageId = pageId
        root.pageSelected(pageId, title)
    }

    function canTransferTreeNode(kind, id) {
        if (!root.databaseActive || !id) return false
        // Linked and folder-contained Markdown keep their place under Files.
        if (kind === "page" && isFilePageId(id)) return id.indexOf("doc:") === 0 && id.indexOf("/") < 0
        const node = kind === "page" ? DataStore.getPage(id)
                   : kind === "notebook" ? DataStore.getNotebook(id) : null
        return !!node && Object.keys(node).length > 0 && !node.isIncomingSharedPage
    }

    // Moving a node, or pasting into one, changes the tree; a built-in page allows neither.
    function canChangeTreeNode(kind, id) {
        return canTransferTreeNode(kind, id) && !(kind === "page" && isBuiltInPageId(id))
    }

    function copyTreeNode(kind, id) {
        if (!canTransferTreeNode(kind, id) || isFilePageId(id)) return false
        root._copiedTreeNode = { kind: kind, id: id }
        return true
    }

    function pasteTreeNode(kind, id) {
        const source = root._copiedTreeNode
        if (!source || !canTransferTreeNode(kind, id) || isFilePageId(id)) return false
        const copiedId = DataStore.transferTreeNode(source.kind, source.id, kind, id, true)
        if (!copiedId) return false
        root.loadPagesFromStorage()
        root.revealTypeaheadMatch(root.indexOfPageId(copiedId))
        root.selectPage(copiedId)
        return true
    }

    function moveDestinations(kind, id) {
        const excluded = {}
        const pages = DataStore.getAllPages()
        if (kind === "page") excluded[id] = true
        else pages.forEach(p => { if (p.notebookId === id) excluded[p.pageId] = true })
        // Include descendants even when their rows are collapsed.
        let changed = true
        while (changed) {
            changed = false
            pages.forEach(p => {
                if (excluded[p.parentId] && !excluded[p.pageId]) {
                    excluded[p.pageId] = true
                    changed = true
                }
            })
        }
        const destinations = []
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row.isIncomingSharedPage) continue
            if (row.kind === "notebook" && !(kind === "notebook" && row.notebookId === id)) {
                destinations.push({ pageId: "notebook:" + row.notebookId,
                                    title: row.title, icon: "📁", depth: 0 })
            } else if (row.kind === "page" && !excluded[row.pageId] && !isFilePageId(row.pageId)) {
                destinations.push({ pageId: "page:" + row.pageId,
                                    title: row.title, icon: row.icon, depth: row.depth })
            }
        }
        return destinations
    }

    function beginMoveTreeNode(kind, id) {
        if (!canTransferTreeNode(kind, id)) return false
        root._movingTreeNode = { kind: kind, id: id }
        moveTreePicker.dialogTitle = kind === "notebook" ? qsTr("Move notebook to…") : qsTr("Move page to…")
        moveTreePicker.pages = moveDestinations(kind, id)
        moveTreePicker.open()
        return true
    }

    function openContextMenu(kind, pageId, notebookId, title) {
        if (!root.enableContextMenu) return
        if (kind === "trash-page") {
            trashPageContextMenu.targetEntry = workspaceRowEntry(kind, notebookId)
            if (trashPageContextMenu.targetEntry.pageId) trashPageContextMenu.popup()
            return
        }
        if (kind === "file" || kind === "file-folder" || kind === "trash-item") {
            if (!root.filesController) return
            fileContextMenu.targetKind = kind
            fileContextMenu.targetEntry = workspaceRowEntry(kind, notebookId)
            fileContextMenu.popup()
            return
        }
        if (kind !== "page" && kind !== "notebook") return
        const menu = pageContextMenuLoader.item
        if (!menu) return
        menu.targetKind = kind
        menu.targetPageId = pageId
        menu.targetNotebookId = notebookId
        menu.targetTitle = title
        menu.popup()
    }

    function openContextMenuForCurrentRow() {
        if (!root.enableContextMenu) return false
        const idx = currentListRow() >= 0 ? currentListRow() : indexOfPageId(root.selectedPageId)
        if (idx < 0 || idx >= pageModel.count || !rowVisible(idx)) return false
        const row = pageModel.get(idx)
        if (!row) return false
        root.ensureContextTargetSelected(
            row.kind || "page",
            row.pageId || "",
            row.notebookId || "",
            idx
        )
        root.openContextMenu(row.kind || "page", row.pageId || "", row.notebookId || "", row.title || "")
        return true
    }

    function requestDeleteNotebook(notebookId, title) {
        if (!notebookId || notebookId === "") return
        root._pendingDeleteNotebookId = notebookId
        root._pendingDeleteNotebookTitle = title || ""
        deleteNotebookDeletePages.checked = false
        deleteNotebookDialog.open()
    }

    function selectPage(pageId) {
        if (!pageId || pageId === "") return false
        for (let i = 0; i < pageModel.count; i++) {
            const page = pageModel.get(i)
            if (page && page.kind === "page" && page.pageId === pageId) {
                root.selectedPageId = pageId
                setSingleSelectionAtIndex(i)
                pageSelected(pageId, page.title)
                return true
            }
        }
        return false
    }
    
    function ensureInitialPage(preferredPageId) {
        // Select preferred page when present, else the first page of the user's own (never the
        // built-in template variable reference, so a workspace without notes opens on no page).
        if (preferredPageId && preferredPageId !== "" && selectPage(preferredPageId)) {
            return
        }
        for (let i = 0; i < pageModel.count; i++) {
            const row = pageModel.get(i)
            if (row && row.kind === "page" && !(DataStore && DataStore.isBuiltInPage(row.pageId))) {
                root.selectedPageId = row.pageId
                setSingleSelectionAtIndex(i)
                pageSelected(row.pageId, row.title)
                return
            }
        }
    }
    
    function createDefaultPages() {
        if (DataStore) {
            DataStore.seedDefaultPages()
            loadPagesFromStorage()
            return
        }
        pageModel.clear()
        pageModel.append({ kind: "page", pageId: "default-getting-started", notebookId: "", title: qsTranslate("zinc::ui::DataStore", "Getting Started"), parentId: "", expanded: true, depth: 0, hasChildren: false, rowVisible: true })
        pageModel.append({ kind: "page", pageId: "default-projects", notebookId: "", title: qsTranslate("zinc::ui::DataStore", "Projects"), parentId: "", expanded: true, depth: 0, hasChildren: false, rowVisible: true })
        pageModel.append({ kind: "page", pageId: "default-work-project", notebookId: "", title: qsTranslate("zinc::ui::DataStore", "Work Project"), parentId: "default-projects", expanded: true, depth: 1, hasChildren: false, rowVisible: true })
        pageModel.append({ kind: "page", pageId: "default-personal", notebookId: "", title: qsTranslate("zinc::ui::DataStore", "Personal"), parentId: "", expanded: true, depth: 0, hasChildren: false, rowVisible: true })
        refreshTreeDerivedState()
        savePagesToStorage()
    }
    
    // Rows under collapsed parents get no delegate at all.
    VisibleRowsProxyModel {
        id: visibleRows
        sourceModel: pageModel
    }

    PageTreeModel {
        id: pageModel
        numericTitleSort: root.numericTitleSort
        sharedOnly: root.sharedOnly
        sharedPagesFirst: root.sharedPagesFirst
        onSharedPagesFirstChanged: {
            if (!root._componentReady) return
            root._lastTreeSnapshotKey = ""
            root.loadPagesFromStorage()
            root.pagesChanged()
        }
        onSharedOnlyChanged: {
            if (!root._componentReady) return
            root._lastTreeSnapshotKey = ""
            root.loadPagesFromStorage()
            root.pagesChanged()
        }
        // Re-sort only after the model itself has the new comparison mode.
        onNumericTitleSortChanged: {
            if (!root._componentReady) return
            root._lastTreeSnapshotKey = ""
            root.loadPagesFromStorage()
            root.pagesChanged()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: ThemeManager.spacingSmall
        
        // Top controls (New Page / New Notebook / Sort)
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            spacing: ThemeManager.spacingSmall
            visible: root.showNewPageButton || root.showNewNotebookButton || root.showSortButton
            
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 36
                visible: root.showNewPageButton
                radius: ThemeManager.radiusSmall
                color: newPageMouse.containsMouse || newPageMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    DocumentIcon {
                        color: ThemeManager.accent
                        pixelSize: ThemeManager.fontSizeLarge
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("New Page")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }
                }

                MouseArea {
                    id: newPageMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.createPage("")
                }
            }

            Rectangle {
                Layout.preferredWidth: 144
                Layout.preferredHeight: 36
                visible: root.showNewNotebookButton
                radius: ThemeManager.radiusSmall
                color: newNotebookMouse.containsMouse || newNotebookMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: "📁"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("New Notebook")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: newNotebookMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.beginNewNotebook()
                }
            }

            Item {
                Layout.fillWidth: true
                visible: !root.showNewPageButton
            }

            Rectangle {                
                Layout.preferredHeight: 36
                visible: root.showSortButton
                implicitWidth: sortButtonRow.implicitWidth + ThemeManager.spacingSmall + 20
                radius: ThemeManager.radiusSmall
                color: sortMouse.containsMouse || sortMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border

                RowLayout {
                    id: sortButtonRow
                    anchors.fill: parent
                    implicitWidth: sortIcon.implicitWidth + sortText.implicitWidth 
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    Text {
                        id: sortIcon
                        text: "⇅"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        id: sortText
                        Layout.fillWidth: true
                        text: qsTr("Sort")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: sortMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: sortMenu.popup()
                }

                Menu {
                    id: sortMenu
                    modal: true

                    MenuItem {
                        text: qsTr("Alphabetical")
                        checkable: true
                        checked: root.sortMode === "alphabetical"
                        onTriggered: root.sortMode = "alphabetical"
                    }
                    MenuItem {
                        text: qsTr("Updated at")
                        checkable: true
                        checked: root.sortMode === "updatedAt"
                        onTriggered: root.sortMode = "updatedAt"
                    }
                    MenuItem {
                        text: qsTr("Created at")
                        checkable: true
                        checked: root.sortMode === "createdAt"
                        onTriggered: root.sortMode = "createdAt"
                    }
                }
            }
        }

        // Inline notebook creation row (replaces dialog).
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: root._inlineMode === "newNotebook" ? root._inlineRowHeight : 0
            Layout.maximumHeight: Layout.preferredHeight
            clip: true

            Rectangle {
                anchors.fill: parent
                visible: root._inlineMode === "newNotebook"
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: "📁"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    TextField {
                        id: newNotebookField
                        objectName: root.objectName + "_newNotebookField"
                        Layout.fillWidth: true
                        height: root._inlineRowHeight - ThemeManager.spacingSmall * 2
                        placeholderText: qsTr("Notebook name")
                        color: ThemeManager.text
                        placeholderTextColor: ThemeManager.textMuted
                        selectionColor: ThemeManager.accent
                        selectedTextColor: "white"
                        text: root._inlineText
                        leftPadding: ThemeManager.spacingSmall
                        rightPadding: ThemeManager.spacingSmall
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: ThemeManager.surfaceHover
                            border.width: 1
                            border.color: ThemeManager.border
                        }
                        onTextChanged: root._inlineText = text
                        onAccepted: root.commitInlineEdit()
                        Keys.onEscapePressed: root.cancelInlineEdit()
                    }

                    ToolButton {
                        visible: !root._isMobile
                        text: qsTr("Create")
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeSmall
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: root.commitInlineEdit()
                    }

                    ToolButton {
                        visible: !root._isMobile
                        text: qsTr("Cancel")
                        contentItem: Text {
                            text: parent.text
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeSmall
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: root.cancelInlineEdit()
                    }
                }
            }
        }
        
        ListView {
            id: pageList
            objectName: root.objectName + "_list"

            Layout.fillWidth: true
            Layout.fillHeight: true
            model: visibleRows
            clip: true
            pixelAligned: true
            highlightMoveDuration: 0
            highlightResizeDuration: 0
            spacing: 0
            displayMarginBeginning: 400
            displayMarginEnd: 800
            cacheBuffer: root._dragKeepRowsAlive ? 1000000 : height
            boundsBehavior: Flickable.StopAtBounds
            onContentYChanged: {
                root.rememberStableViewportMetrics()
                root.refreshDragAfterScroll()
            }
            onVisibleChanged: root.uiDebugPageTree("pageList.visibleChanged")
            onCountChanged: root.uiDebugPageTree("pageList.countChanged")
            onContentHeightChanged: {
                root.logSignificantContentHeightChange()
                root.handleSuspectContentHeightCollapse()
                root.schedulePageListViewportClamp()
            }
            onHeightChanged: {
                root.schedulePageListViewportClamp()
                root.uiDebugPageTree("pageList.heightChanged")
            }
            onCurrentIndexChanged: root.logCurrentIndexChange()

            ScrollBar.vertical: ScrollBar {
                id: pageListScrollBar
                policy: ScrollBar.AsNeeded
                hoverEnabled: true
                active: pageTreeHoverHandler.hovered || pageList.moving || pageList.flicking || hovered || pressed
                visible: active
                opacity: active ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 1000 } }                
            }

            WheelHandler {
                target: null
                acceptedDevices: PointerDevice.Mouse

                function wheelPixels(wheel) {
                    if (!wheel) return 0
                    if (wheel.pixelDelta && wheel.pixelDelta.y !== 0) return wheel.pixelDelta.y
                    if (wheel.angleDelta && wheel.angleDelta.y !== 0) return (wheel.angleDelta.y / 120) * 120
                    return 0
                }

                onWheel: function(wheel) {
                    const dy = wheelPixels(wheel)
                    if (dy === 0) return
                    pageList["contentY"] = root.clampPageListContentY(pageList.contentY - dy)
                    wheel.accepted = true
                }
            }

            DropArea {
                anchors.fill: parent
                onEntered: function(drag) {
                    root.uiDebugPageTree("drag:rootDropEntered", {
                        dragHasUrls: drag && drag.hasUrls,
                        dropX: drag ? Math.round(drag.x) : -1,
                        dropY: drag ? Math.round(drag.y) : -1,
                        indexAtDrop: drag ? listRowAt(drag.x, drag.y) : -1,
                        dragActive: root._dragActive,
                        dragY: Math.round(root._dragY),
                        hotSpotX: Math.round(root._dragHotSpotX),
                        hotSpotY: Math.round(root._dragHotSpotY)
                    })
                }
                onDropped: function(drop) {
                    if (!drop) return
                    if (drop.hasUrls && drop.urls && drop.urls.length > 0) {
                        root.uiDebugPageTree("drag:rootDropFiles", {
                            urlCount: drop.urls.length,
                            dropX: Math.round(drop.x),
                            dropY: Math.round(drop.y),
                            indexAtDrop: listRowAt(drop.x, drop.y),
                            dragActive: root._dragActive
                        })
                        root.importDroppedFiles(drop.urls, "root", "", "")
                        drop.accepted = true
                        return
                    }
                    if (!drop.mimeData) {
                        root.uiDebugPageTree("drag:rootDropMissingMime", {
                            dropX: Math.round(drop.x),
                            dropY: Math.round(drop.y),
                            indexAtDrop: listRowAt(drop.x, drop.y),
                            dragActive: root._dragActive
                        })
                        return
                    }
                    const idx = listRowAt(drop.x, drop.y)
                    if (idx >= 0) return
                    const draggedId = drop.mimeData.getDataAsString("application/x-zinc-page")
                    if (!draggedId || draggedId === "") {
                        root.uiDebugPageTree("drag:rootDropMissingPageMime", {
                            dropX: Math.round(drop.x),
                            dropY: Math.round(drop.y),
                            indexAtDrop: idx,
                            dragActive: root._dragActive
                        })
                        return
                    }
                    root.uiDebugPageTree("drag:rootDropPage", {
                        draggedId: draggedId,
                        dropX: Math.round(drop.x),
                        dropY: Math.round(drop.y),
                        indexAtDrop: idx,
                        dragActive: root._dragActive
                    })
                    root.movePageTo("root", "", "", draggedId)
                }
            }

            Keys.onPressed: function(event) {
                if (event.matches(StandardKey.Copy) || event.matches(StandardKey.Paste)) {
                    const row = pageModel.get(root.currentKeyboardIndex())
                    if (row && (row.kind === "page" || row.kind === "notebook")) {
                        const id = row.kind === "page" ? row.pageId : row.notebookId
                        if (event.matches(StandardKey.Copy)) root.copyTreeNode(row.kind, id)
                        else root.pasteTreeNode(row.kind, id)
                    }
                    event.accepted = true
                    return
                }
                if (event.key === Qt.Key_Menu ||
                    (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                    event.accepted = root.openContextMenuForCurrentRow()
                    return
                }
                if (event.key === Qt.Key_Down) {
                    event.accepted = true
                    const from = currentListRow() >= 0 ? currentListRow() : indexOfPageId(root.selectedPageId)
                    if (from < 0) {
                        highlightIndex(nextVisibleIndex(-1))
                        return
                    }
                    highlightIndex(nextVisibleIndex(from))
                    return
                }
                if (event.key === Qt.Key_Up) {
                    event.accepted = true
                    const from = currentListRow() >= 0 ? currentListRow() : indexOfPageId(root.selectedPageId)
                    if (from < 0) {
                        highlightIndex(previousVisibleIndex(pageModel.count))
                        return
                    }
                    highlightIndex(previousVisibleIndex(from))
                    return
                }
                if (event.key === Qt.Key_Right || event.key === Qt.Key_Left) {
                    event.accepted = true
                    const idx = currentKeyboardIndex()
                    if (root.expandedAtIndex(idx) !== (event.key === Qt.Key_Right)) {
                        root.toggleExpandedAtIndex(idx)
                    }
                    return
                }
                if (event.key === Qt.Key_Tab && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))) {
                    event.accepted = true
                    root.editorFocusRequested()
                    return
                }
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    event.accepted = true
                    const idx = currentListRow() >= 0 ? currentListRow() : indexOfPageId(root.selectedPageId)
                    if (idx < 0 || idx >= pageModel.count) return
                    if (!rowVisible(idx)) return
                    const page = pageModel.get(idx)
                    if (!page) return
                    root.activateRow(page.kind || "page", page.pageId || "", page.notebookId || "", page.title || "")
                    if (page.kind === "page") {
                        root.pageActivatedByKeyboard(page.pageId, page.title)
                    }
                    return
                }
                if (event.key === Qt.Key_PageDown) {
                    event.accepted = true
                    navigatePageByScreen(1)
                    return
                }
                if (event.key === Qt.Key_PageUp) {
                    event.accepted = true
                    navigatePageByScreen(-1)
                    return
                }
                if (event.key === Qt.Key_Home) {
                    event.accepted = true
                    navigateToBoundary(-1)
                    return
                }
                if (event.key === Qt.Key_End) {
                    event.accepted = true
                    navigateToBoundary(1)
                    return
                }
                if (root.handleTypeahead(event)) {
                    event.accepted = true
                    return
                }
            }

            delegate: Item {
                id: delegateItem
                // index counts visible rows; sourceRow is this row's index in pageModel.
                readonly property int sourceRow: model.sourceRow
                objectName: "pageTreeRow_" + sourceRow
                width: pageList.width

                HoverHandler {
                    id: rowHoverHandler
                    acceptedDevices: PointerDevice.Mouse
                }

                readonly property bool rowIsVisible: !!model.rowVisible
                readonly property bool rowHasKids: !!model.hasChildren
                readonly property bool rowIsCollapsedFolder: rowHasKids && !model.expanded
                readonly property point pointerInRow: delegateItem.mapFromItem(
                    null,
                    pageTreeHoverHandler.point.scenePosition.x,
                    pageTreeHoverHandler.point.scenePosition.y
                )
                readonly property bool pointerWithinRow: pageTreeHoverHandler.hovered
                    && rowIsVisible
                    && pointerInRow.x >= 0
                    && pointerInRow.x < delegateItem.width
                    && pointerInRow.y >= 0
                    && pointerInRow.y < delegateItem.rowHeight
                readonly property bool rowHovered: rowHoverHandler.hovered
                    || pointerWithinRow
                    || delegateMouseArea.containsMouse
                    || arrowMouse.containsMouse
                    || addChildMouse.containsMouse
                    || menuMouse.containsMouse
                property bool rowPressHeld: false
                readonly property int baseRowHeight: collapsed
                    ? 32
                    : (root._isMobile ? root.actionButtonSize : ThemeManager.treeRowHeight)
                readonly property int rowHeight: Math.max(baseRowHeight,
                                                         (!collapsed && titleText && titleText.visible)
                                                            ? Math.ceil(titleText.paintedHeight) + 8
                                                            : baseRowHeight)
                readonly property bool hasNextVisible: rowIsVisible && index + 1 < pageList.count
                readonly property int rowGap: hasNextVisible ? 2 : 0
                readonly property bool showsDragPlaceholder: root._dragActive
                    && root._dragPlaceholderIndex === sourceRow
                    && (model.pageId || "") !== root._draggedPageId
                readonly property int dragPlaceholderGap: showsDragPlaceholder ? Math.max(18, Math.min(rowHeight, root._inlineRowHeight)) : 0
                readonly property bool rowIsDraggedSource: root._dragActive && (model.pageId || "") === root._draggedPageId

                function dragDebugPayload(source, extra) {
                    const payload = {
                        source: source,
                        rowIndex: delegateItem.sourceRow,
                        rowKind: model.kind || "page",
                        pageId: model.pageId || "",
                        notebookId: model.notebookId || "",
                        title: model.title || "",
                        rowVisible: delegateItem.rowIsVisible,
                        rowHovered: delegateItem.rowHovered,
                        mouseContains: delegateMouseArea.containsMouse,
                        desktopEnabled: desktopDragHandler.enabled,
                        desktopActive: desktopDragHandler.active,
                        mobileEnabled: mobileDragHandler.enabled,
                        mobileActive: mobileDragHandler.active,
                        dragActive: root._dragActive,
                        draggedPageId: root._draggedPageId,
                        dragSource: root._dragSource,
                        dragY: Math.round(root._dragY),
                        hotSpotX: Math.round(root._dragHotSpotX),
                        hotSpotY: Math.round(root._dragHotSpotY)
                    }
                    const details = extra || {}
                    for (const key in details) {
                        payload[key] = details[key]
                    }
                    return payload
                }

                height: rowIsVisible ? (rowIsDraggedSource ? 0 : (rowHeight + rowGap + dragPlaceholderGap)) : 0
                visible: rowIsVisible
                Component.onDestruction: {
                    // The delegate owns the drag grab; losing it mid-drag must not leave a stale drag behind.
                    if (root._dragActive && rowBackground.pageId !== "" && rowBackground.pageId === root._draggedPageId) {
                        root.finishDragProfile(root._dragSource, "delegateDestroyed")
                        root.resetPageDragState()
                    }
                }
                Behavior on height {
                    enabled: root._dragActive
                    NumberAnimation { duration: 90; easing.type: Easing.OutCubic }
                }

                Rectangle {
                    id: rowBackground
                    objectName: "pageTree_rowBackground"
                    width: parent.width
                    height: delegateItem.rowHeight
                    y: delegateItem.dragPlaceholderGap
                    visible: delegateItem.visible
                    // Hidden via opacity: an invisible item would drop the active drag grab.
                    opacity: delegateItem.rowIsDraggedSource ? 0 : 1
                    radius: ThemeManager.radiusSmall
                    readonly property bool selected: root.isRowSelectedAtIndex(delegateItem.sourceRow)
                    readonly property bool keyboardCurrent: pageList.activeFocus && pageList.currentIndex === index
                    border.width: keyboardCurrent ? 2 : 0
                    border.color: ThemeManager.accent
                    readonly property string pageId: model.pageId || ""
                    readonly property bool draggingThisRow: root._isMobile ? mobileDragHandler.active : desktopDragHandler.active
                    readonly property bool rowLifted: draggingThisRow || delegateItem.rowPressHeld
                    Behavior on y { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }
                    color: selected
                        ? ThemeManager.surfaceActive
                        : (keyboardCurrent
                            ? ThemeManager.surfaceHover
                            : (delegateItem.rowHovered || delegateMouseArea.pressed ? ThemeManager.surfaceHover : "transparent"))

                    DragHandler {
                        id: desktopDragHandler
                        enabled: !root._isMobile && model.kind === "page" && !model.isIncomingSharedPage
                                 && !root.isBuiltInPageId(model.pageId)
                        target: null
                        grabPermissions: PointerHandler.CanTakeOverFromAnything

                        onActiveChanged: {
                            const sceneX = desktopDragHandler.centroid.scenePosition.x
                            const sceneY = desktopDragHandler.centroid.scenePosition.y
                            if (desktopDragHandler.active) {
                                delegateItem.rowPressHeld = false
                                // Grab the chip where the row was pressed so it stays under the cursor.
                                const hotSpot = dragChip.mapFromItem(rowBackground,
                                                                     desktopDragHandler.centroid.pressPosition.x,
                                                                     desktopDragHandler.centroid.pressPosition.y)
                                root.beginPageDrag("desktop", model.pageId || "", dragChip.snapshot(),
                                                   sceneX, sceneY, hotSpot.x, hotSpot.y)
                            } else {
                                root.endPageDrag("desktop", sceneX, sceneY)
                            }
                            root.uiDebugPageTree("drag:desktopActiveChanged",
                                                 delegateItem.dragDebugPayload("desktopActiveChanged"))
                        }

                        onCentroidChanged: {
                            if (!desktopDragHandler.active) return
                            root.updateDragPointerAtScene(desktopDragHandler.centroid.scenePosition.x,
                                                          desktopDragHandler.centroid.scenePosition.y)
                            const now = Date.now()
                            if (now - root._dragLastPlaceholderUpdateAtMs < root._desktopDragPlaceholderIntervalMs) {
                                root.recordDragProfileSkippedMove("desktop")
                                return
                            }
                            root._dragLastPlaceholderUpdateAtMs = now
                            root.updateDragPlaceholderAtScene(desktopDragHandler.centroid.scenePosition.x,
                                                              desktopDragHandler.centroid.scenePosition.y)
                        }
                    }

                    DropArea {
                        anchors.fill: parent
                        onEntered: function(drag) {
                            root.uiDebugPageTree("drag:rowDropEntered",
                                                 delegateItem.dragDebugPayload("rowDropEntered", {
                                                     dragHasUrls: drag && drag.hasUrls,
                                                     dropX: drag ? Math.round(drag.x) : -1,
                                                     dropY: drag ? Math.round(drag.y) : -1
                                                 }))
                        }
                        onDropped: function(drop) {
                            if (!drop) return
                            if (drop.hasUrls && drop.urls && drop.urls.length > 0) {
                                root.uiDebugPageTree("drag:rowDropFiles",
                                                     delegateItem.dragDebugPayload("rowDropFiles", {
                                                         urlCount: drop.urls.length,
                                                         dropX: Math.round(drop.x),
                                                         dropY: Math.round(drop.y)
                                                     }))
                                root.importDroppedFiles(drop.urls, model.kind || "page", model.pageId || "", model.notebookId || "")
                                drop.accepted = true
                                return
                            }
                            if (!drop.mimeData) {
                                root.uiDebugPageTree("drag:rowDropMissingMime",
                                                     delegateItem.dragDebugPayload("rowDropMissingMime", {
                                                         dropX: Math.round(drop.x),
                                                         dropY: Math.round(drop.y)
                                                     }))
                                return
                            }
                            const draggedId = drop.mimeData.getDataAsString("application/x-zinc-page")
                            if (!draggedId || draggedId === "") {
                                root.uiDebugPageTree("drag:rowDropMissingPageMime",
                                                     delegateItem.dragDebugPayload("rowDropMissingPageMime", {
                                                         dropX: Math.round(drop.x),
                                                         dropY: Math.round(drop.y)
                                                     }))
                                return
                            }
                            root.uiDebugPageTree("drag:rowDropPage",
                                                 delegateItem.dragDebugPayload("rowDropPage", {
                                                     draggedId: draggedId,
                                                     dropX: Math.round(drop.x),
                                                     dropY: Math.round(drop.y)
                                                 }))
                            root.movePageTo(model.kind || "page", model.pageId || "", model.notebookId || "", draggedId)
                            drop.accepted = true
                        }
                    }

                    Rectangle {
                        id: dragChip
                        readonly property real chipPaddingX: ThemeManager.spacingSmall
                        readonly property real chipX: collapsed
                            ? ThemeManager.spacingSmall
                            : ThemeManager.spacingSmall + model.depth * root._treeIndentWidth
                        readonly property real maxTitleWidth: Math.max(0,
                            rowBackground.width - chipX - treeRowIcon.implicitWidth - chipPaddingX * 4)
                        readonly property real chipTitleWidth: collapsed
                            ? 0
                            : Math.min(titleText.paintedWidth, maxTitleWidth)
                        readonly property real chipWidth: Math.ceil(chipPaddingX * 2
                            + treeRowIcon.implicitWidth
                            + (collapsed ? 0 : ThemeManager.spacingSmall + chipTitleWidth))
                        readonly property real chipHeight: Math.ceil(Math.max(
                            treeRowIcon.implicitHeight,
                            collapsed ? 0 : titleText.paintedHeight) + 8)

                        // Shown in place for a press-and-hold; once dragging, the root overlay chip takes over.
                        x: chipX
                        y: Math.max(0, (rowBackground.height - height) / 2)
                        width: chipWidth
                        height: Math.min(rowBackground.height, chipHeight)
                        visible: rowBackground.rowLifted && !rowBackground.draggingThisRow
                        z: 20
                        radius: ThemeManager.radiusSmall
                        color: ThemeManager.surfaceActive
                        border.width: 1
                        border.color: ThemeManager.accent

                        function snapshot() {
                            return {
                                icon: treeRowIcon.text,
                                title: collapsed ? "" : titleText.text,
                                titleWidth: chipTitleWidth,
                                width: width,
                                height: height,
                                iconPixelSize: treeRowIcon.font.pixelSize,
                                titlePixelSize: titleText.font.pixelSize
                            }
                        }

                        Row {
                            anchors.fill: parent
                            anchors.leftMargin: dragChip.chipPaddingX
                            anchors.rightMargin: dragChip.chipPaddingX
                            spacing: ThemeManager.spacingSmall

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: treeRowIcon.text
                                font.pixelSize: treeRowIcon.font.pixelSize
                                color: ThemeManager.text
                            }

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: dragChip.chipTitleWidth
                                visible: !collapsed
                                text: titleText.text
                                color: ThemeManager.text
                                font.pixelSize: titleText.font.pixelSize
                                elide: Text.ElideRight
                                wrapMode: Text.NoWrap
                            }
                        }
                    }
                    
                    // Background MouseArea for hover and page selection (z = 0)
                    MouseArea {
                        id: delegateMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        z: 0
                        enabled: !(root._inlineMode === "rename" &&
                                   ((root._inlineKind === "page" && (model.pageId || "") === root._inlinePageId) ||
                                    (root._inlineKind === "notebook" && (model.notebookId || "") === root._inlineNotebookId)))
                        
                        onPressed: function(mouse) {
                            delegateItem.rowPressHeld = false
                            root.uiDebugPageTree("drag:rowMousePressed",
                                                 delegateItem.dragDebugPayload("rowMousePressed", {
                                                     button: mouse.button,
                                                     buttons: mouse.buttons,
                                                     mouseX: Math.round(mouse.x),
                                                     mouseY: Math.round(mouse.y)
                                                 }))
                            if (mouse.button === Qt.RightButton) {
                                root.ensureContextTargetSelected(
                                    model.kind || "page",
                                    model.pageId || "",
                                    model.notebookId || "",
                                    delegateItem.sourceRow
                                )
                                root.openContextMenu(model.kind || "page", model.pageId || "", model.notebookId || "", model.title || "")
                                mouse.accepted = true
                            }
                        }

                        onPressAndHold: function(mouse) {
                            if (mouse.button === Qt.LeftButton && model.kind === "page") {
                                delegateItem.rowPressHeld = true
                            }
                            root.uiDebugPageTree("drag:rowMousePressAndHold",
                                                 delegateItem.dragDebugPayload("rowMousePressAndHold", {
                                                     button: mouse.button,
                                                     buttons: mouse.buttons,
                                                     mouseX: Math.round(mouse.x),
                                                     mouseY: Math.round(mouse.y)
                                                 }))
                        }

                        onReleased: delegateItem.rowPressHeld = false
                        onCanceled: delegateItem.rowPressHeld = false

                        onClicked: function(mouse) {
                            if (mouse.button === Qt.LeftButton) {
                                pageList.currentIndex = index
                                if (mouse.modifiers & Qt.ShiftModifier) {
                                    root.selectRangeToIndex(delegateItem.sourceRow)
                                    mouse.accepted = true
                                    return
                                }
                                if (mouse.modifiers & Qt.ControlModifier) {
                                    root.toggleSelectionAtIndex(delegateItem.sourceRow)
                                    mouse.accepted = true
                                    return
                                }
                                root.setSingleSelectionAtIndex(delegateItem.sourceRow)
                                root.handleRowTap(model.kind || "page", model.pageId || "", model.notebookId || "", model.title || "")
                                root.applyLeftClickFocusBehavior(model.kind || "page")
                                mouse.accepted = true
                            }
                        }
                    }
                    
		            RowLayout {
		                anchors.fill: parent
		                anchors.leftMargin: collapsed ? ThemeManager.spacingSmall : (ThemeManager.spacingSmall + model.depth * root._treeIndentWidth)
		                anchors.rightMargin: ThemeManager.spacingSmall
		                spacing: ThemeManager.spacingSmall
		                z: 1
                        opacity: rowBackground.rowLifted ? 0 : 1
	                
                    // Left affordance: the node icon doubles as the expand/collapse control.
                    // The icon is shown by default; hovering a row with children swaps in the glyph.
                    Item {
                        id: treeRowIconSlot
                        readonly property bool showExpandGlyph: delegateItem.rowHasKids && delegateItem.rowHovered
                        Layout.fillHeight: true
                        Layout.alignment: Qt.AlignVCenter
                        Layout.preferredWidth: root._treeIconSlotWidth
                        Layout.minimumWidth: root._treeIconSlotWidth

                        Text {
                            id: treeRowIcon
                            objectName: "pageTreeNodeIcon_" + delegateItem.sourceRow
                            anchors.centerIn: parent
                            visible: !treeRowIconSlot.showExpandGlyph && model.kind !== "shared-user"
                            text: model.kind === "notebook" ? "📁" : (model.icon || "📄")
                            color: ThemeManager.text
                            font.pixelSize: collapsed ? 14 : 12
                        }

                        UserAvatar {
                            readonly property var profile: model.kind === "shared-user"
                                ? root.sharedUserProfileForNode(model.notebookId) : null
                            objectName: "pageTreeUserAvatar_" + delegateItem.sourceRow
                            anchors.centerIn: parent
                            visible: !!profile && !treeRowIconSlot.showExpandGlyph
                            size: collapsed ? 18 : 16
                            name: model.title || ""
                            avatar: profile ? profile.avatar : ""
                            userColor: profile ? profile.color : ThemeManager.accent
                        }

                        Text {
                            id: expandGlyph
                            objectName: "pageTreeExpandGlyph_" + delegateItem.sourceRow
                            anchors.centerIn: parent
                            visible: treeRowIconSlot.showExpandGlyph
                            text: delegateItem.rowHasKids ? (model.expanded ? "﹀" : "〉") : ""
                            color: ThemeManager.textMuted
                            font.pixelSize: collapsed ? 11 : 10
                        }

                        MouseArea {
                            id: arrowMouse
                            objectName: "pageTreeExpandButton_" + delegateItem.sourceRow
                            anchors.fill: parent
                            enabled: delegateItem.rowHasKids
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: function(mouse) {
                                root.toggleExpandedAtIndex(delegateItem.sourceRow)
                                mouse.accepted = true
                            }
                        }
                    }

	                // Page title
	                Item {
	                    Layout.fillWidth: true
	                    Layout.fillHeight: true
	                    Layout.alignment: Qt.AlignVCenter
	                    visible: !collapsed

                    readonly property bool editingThisRow: root._inlineMode === "rename" &&
                        ((root._inlineKind === "page" && (model.pageId || "") === root._inlinePageId) ||
                         (root._inlineKind === "notebook" && (model.notebookId || "") === root._inlineNotebookId))

                    Text {
                        id: titleText
                        objectName: "pageTreeTitleText_" + delegateItem.sourceRow
                        anchors.fill: parent
                        text: {
                            // Depend only on _cursorPageSetRevision (changes when cursors move
                            // between pages) rather than remoteCursorsRevision (changes on every
                            // cursor-position tick), cutting re-evaluations from O(pages × ticks)
                            // down to O(cursor-page-switches).
                            const _rev = root._cursorPageSetRevision
                            const pid = model.pageId || ""
                            const title = root.rowDisplayTitle(model.kind || "", model.title || "")
                            if (!root._cursorPageSet[pid]) return title
                            return root.titleWithCursorSuffix(pid, title)
                        }
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeSmall
                        elide: root.titleDisplayMode === "truncate" ? Text.ElideRight : Text.ElideNone
                        wrapMode: root.titleDisplayMode === "truncate" ? Text.NoWrap : Text.Wrap
                        verticalAlignment: Text.AlignVCenter
                        visible: !parent.editingThisRow
                    }

                    Loader {
                        anchors.fill: parent
                        active: parent.editingThisRow
                        visible: parent.editingThisRow

                        sourceComponent: TextField {
                            objectName: root.objectName + "_renameField"
                            color: ThemeManager.text
                            placeholderTextColor: ThemeManager.textMuted
                            selectionColor: ThemeManager.accent
                            selectedTextColor: "white"
                            text: root._inlineText
                            leftPadding: ThemeManager.spacingSmall
                            rightPadding: ThemeManager.spacingSmall
                            background: Rectangle {
                                radius: ThemeManager.radiusSmall
                                color: ThemeManager.surfaceHover
                                border.width: 1
                                border.color: ThemeManager.border
                            }
                            onTextChanged: root._inlineText = text
                            onAccepted: root.commitInlineEdit()
                            Keys.onEscapePressed: root.cancelInlineEdit()
                            Component.onCompleted: {
                                root._activeRenameField = this
                                forceActiveFocus()
                                selectAll()
                            }
                        }
                    }
                }

	                // Mobile drag handle (prevents interfering with scroll flick).
	                Item {
                        id: mobileDragHandle
	                    Layout.fillHeight: true
	                    Layout.alignment: Qt.AlignVCenter
	                    Layout.preferredWidth: 18
	                    width: 18
                    visible: root._isMobile && (model.kind === "page") && !model.isIncomingSharedPage && !collapsed &&
                             (rowBackground.selected || mobileDragHandler.active)

                    Text {
                        anchors.centerIn: parent
                        text: "≡"
                        color: ThemeManager.textMuted
                        font.pixelSize: 12
                    }

                    DragHandler {
                        id: mobileDragHandler
                        enabled: root._isMobile && model.kind === "page" && !model.isIncomingSharedPage
                        target: null
                        grabPermissions: PointerHandler.CanTakeOverFromAnything

                        onActiveChanged: {
                            const sceneX = mobileDragHandler.centroid.scenePosition.x
                            const sceneY = mobileDragHandler.centroid.scenePosition.y
                            if (mobileDragHandler.active) {
                                delegateItem.rowPressHeld = false
                                const hotSpot = dragChip.mapFromItem(mobileDragHandle,
                                    mobileDragHandler.centroid.pressPosition.x,
                                    mobileDragHandler.centroid.pressPosition.y
                                )
                                root.beginPageDrag("mobile", model.pageId || "", dragChip.snapshot(),
                                                   sceneX, sceneY, hotSpot.x, hotSpot.y)
                            } else {
                                root.endPageDrag("mobile", sceneX, sceneY)
                            }
                            root.uiDebugPageTree("drag:mobileActiveChanged",
                                                 delegateItem.dragDebugPayload("mobileActiveChanged"))
                        }

                        onCentroidChanged: {
                            if (!mobileDragHandler.active) return
                            root.updateDragPointerAtScene(mobileDragHandler.centroid.scenePosition.x,
                                                          mobileDragHandler.centroid.scenePosition.y)
                            root.updateDragPlaceholderAtScene(mobileDragHandler.centroid.scenePosition.x,
                                                              mobileDragHandler.centroid.scenePosition.y)
                        }
                    }
                }
                
	                // Only reserve width while actions are visible so titles can use full row width otherwise.
		                RowLayout {
                        objectName: "pageTreeActionButtons_" + delegateItem.sourceRow
	                    readonly property bool actionsShown: (root.actionsAlwaysVisible || delegateItem.rowHovered) && !collapsed && !rowBackground.rowLifted
	                    readonly property bool addChildShown: root._showAddChildButton && !delegateItem.rowIsCollapsedFolder && !root.workspaceRowHasMenu(model.kind, model.entry)
	                    readonly property int visibleActionCount: addChildShown ? 2 : 1
	                    readonly property int actionsWidth: Math.max(0, visibleActionCount * root._actionButtonWidth + Math.max(0, visibleActionCount - 1) * root._actionButtonSpacing)
	                    readonly property bool reserveActionsWidth: actionsShown
	                    Layout.alignment: Qt.AlignVCenter
	                    Layout.fillHeight: true
	                    Layout.minimumWidth: 0
	                    Layout.preferredWidth: reserveActionsWidth ? actionsWidth : 0
	                    Layout.maximumWidth: reserveActionsWidth ? actionsWidth : 0
	                    spacing: root._actionButtonSpacing
		                    visible: !collapsed && reserveActionsWidth &&
                                     (model.kind === "page" || model.kind === "notebook" || root.workspaceRowHasMenu(model.kind, model.entry)) &&
                                     !model.isIncomingSharedPage
	                    opacity: actionsShown ? 1 : 0
	                    
	                    Rectangle {
	                        id: addChildButton
	                        objectName: "pageTreeAddChildButton_" + delegateItem.sourceRow
	                        Layout.alignment: Qt.AlignVCenter
                            visible: parent.addChildShown
	                        width: root._actionButtonWidth
	                        // Fill the row instead of a fixed height: a button taller than the row
	                        // overflows the layout and pushes the title below the highlight's center.
	                        Layout.fillHeight: true
	                        Layout.maximumHeight: root.actionButtonSize
	                        radius: ThemeManager.radiusSmall
	                        color: addChildMouse.containsMouse || addChildMouse.pressed ? ThemeManager.surfaceActive : "transparent"
                        
                        Text {
                            anchors.centerIn: parent
                            text: "+"
                            color: ThemeManager.textSecondary
                            font.pixelSize: 14
                        }
                        
                        MouseArea {
                            id: addChildMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: parent.parent.actionsShown
                            cursorShape: Qt.PointingHandCursor
                            acceptedButtons: Qt.LeftButton
                            preventStealing: true
                            onPressed: function(mouse) { mouse.accepted = true }
                            onClicked: function(mouse) {
                                if (model.kind === "notebook") {
                                    root.createPageWithNotebook("", model.notebookId || "")
                                } else {
                                    root.createPage(model.pageId)
                                }
                                mouse.accepted = true
                            }
                        }
                    }
                    
	                    Rectangle {
	                        id: menuButton
	                        objectName: "pageTreeMenuButton_" + delegateItem.sourceRow
	                        Layout.alignment: Qt.AlignVCenter
	                        width: root._actionButtonWidth
	                        Layout.fillHeight: true
	                        Layout.maximumHeight: root.actionButtonSize
	                        radius: ThemeManager.radiusSmall
	                        color: menuMouse.containsMouse || menuMouse.pressed ? ThemeManager.surfaceActive : "transparent"
                        
                        Text {
                            anchors.centerIn: parent
                            text: "⋯"
                            color: ThemeManager.textSecondary
                            font.pixelSize: 14
                        }
                        
                        MouseArea {
                            id: menuMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: parent.parent.actionsShown
                            cursorShape: Qt.PointingHandCursor
                            acceptedButtons: Qt.LeftButton
                            preventStealing: true
                            onPressed: function(mouse) { mouse.accepted = true }
                            onClicked: function(mouse) {
                                root.ensureContextTargetSelected(
                                    model.kind || "page",
                                    model.pageId || "",
                                    model.notebookId || "",
                                    delegateItem.sourceRow
                                )
                                root.openContextMenu(model.kind || "page", model.pageId || "", model.notebookId || "", model.title || "")
                                mouse.accepted = true
                            }
                        }
                    }
                }
            }
	        }
	    }
        }
	    
	    // Context menu for workspace file, link and trash rows
	    Menu {
	        id: fileContextMenu
	        objectName: "pageTreeFileContextMenu"
	        property string targetKind: ""
	        property var targetEntry: ({})
	        readonly property bool busy: !!root.filesController && root.filesController.filesBusy
	        palette.window: ThemeManager.surface
	        palette.base: ThemeManager.surface
	        palette.windowText: ThemeManager.text
	        palette.text: ThemeManager.text
	        palette.buttonText: ThemeManager.text
	        palette.highlight: ThemeManager.surfaceHover
	        palette.highlightedText: ThemeManager.text

	        MenuItem {
	            objectName: "pageTreeFileOpenMenuItem"
	            text: qsTr("Open")
	            visible: fileContextMenu.targetKind === "file"
	            height: visible ? implicitHeight : 0
	            enabled: !!fileContextMenu.targetEntry.available
	            onTriggered: root.activateWorkspaceRow("file", fileContextMenu.targetKind === "file"
	                ? (fileContextMenu.targetEntry.linkId ? "link:" + fileContextMenu.targetEntry.linkId
	                                                       : "file:" + fileContextMenu.targetEntry.relativePath) : "")
	        }
	        MenuItem {
	            objectName: "pageTreeFileOpenExternallyMenuItem"
	            text: qsTr("Open in default app")
	            visible: fileContextMenu.targetKind === "file" && root.filePageIdForEntry(fileContextMenu.targetEntry) !== ""
	            height: visible ? implicitHeight : 0
	            onTriggered: root.filesController.openEntry(fileContextMenu.targetEntry)
	        }
	        MenuItem {
	            objectName: "pageTreeFileMoveMenuItem"
	            text: qsTr("Move to…")
	            readonly property string filePageId: fileContextMenu.targetKind === "file"
	                ? root.filePageIdForEntry(fileContextMenu.targetEntry) : ""
	            visible: filePageId !== "" && root.canTransferTreeNode("page", filePageId)
	            height: visible ? implicitHeight : 0
	            onTriggered: root.beginMoveTreeNode("page", filePageId)
	        }
	        MenuItem {
	            objectName: "pageTreeFileRemoveLinkMenuItem"
	            text: qsTr("Remove link")
	            visible: !!fileContextMenu.targetEntry.linkId
	            height: visible ? implicitHeight : 0
	            onTriggered: root.filesController.removeLink(fileContextMenu.targetEntry.linkId)
	        }
	        MenuItem {
	            objectName: "pageTreeFileDeleteMenuItem"
	            text: qsTr("Move to Trash…")
	            visible: fileContextMenu.targetKind !== "trash-item" && !!fileContextMenu.targetEntry.documentId
	            height: visible ? implicitHeight : 0
	            enabled: !fileContextMenu.busy
	            onTriggered: root.filesController.requestDelete(fileContextMenu.targetEntry)
	        }
	        MenuItem {
	            objectName: "pageTreeFileRestoreMenuItem"
	            text: qsTr("Restore")
	            visible: fileContextMenu.targetKind === "trash-item"
	            height: visible ? implicitHeight : 0
	            enabled: !fileContextMenu.busy
	            onTriggered: root.filesController.restoreDocument(fileContextMenu.targetEntry.documentId)
	        }
	    }

	    // Context menu for a trashed page (and the child pages trashed with it)
	    Menu {
	        id: trashPageContextMenu
	        objectName: "pageTreeTrashPageContextMenu"
	        property var targetEntry: ({})
	        palette.window: ThemeManager.surface
	        palette.base: ThemeManager.surface
	        palette.windowText: ThemeManager.text
	        palette.text: ThemeManager.text
	        palette.buttonText: ThemeManager.text
	        palette.highlight: ThemeManager.surfaceHover
	        palette.highlightedText: ThemeManager.text

	        MenuItem {
	            objectName: "pageTreeTrashPageRestoreMenuItem"
	            text: qsTr("Restore")
	            onTriggered: DataStore.restoreTrashedPage(trashPageContextMenu.targetEntry.pageId || "")
	        }
	        MenuItem {
	            objectName: "pageTreeTrashPageDeleteMenuItem"
	            text: qsTr("Delete permanently…")
	            onTriggered: {
	                pageTrashDeleteConfirmation.targetEntry = trashPageContextMenu.targetEntry
	                pageTrashDeleteConfirmation.open()
	            }
	        }
	    }

	    // Context menu for page actions
	    Loader {
	        id: pageContextMenuLoader
        active: root.enableContextMenu

        sourceComponent: Menu {
            id: pageContextMenu
            objectName: "pageTreeContextMenu"
            palette.window: ThemeManager.surface
            palette.base: ThemeManager.surface
            palette.windowText: ThemeManager.text
            palette.text: ThemeManager.text
            palette.buttonText: ThemeManager.text
            palette.highlight: ThemeManager.surfaceHover
            palette.highlightedText: ThemeManager.text
            property string targetKind: "page"
            property string targetPageId: ""
            property string targetNotebookId: ""
            property string targetTitle: ""
            property bool canCollapseAll: false
            property bool canExpandAll: false
            // Markdown files placed in the tree: no note-only actions (rename, delete, share, templates, children).
            readonly property bool targetIsFile: targetKind === "page" && root.isFilePageId(targetPageId)
            // The built-in template variable reference: it can be opened and copied, nothing else.
            readonly property bool targetIsBuiltIn: targetKind === "page" && root.isBuiltInPageId(targetPageId)

            function refreshExpansionActions() {
                canCollapseAll = root.hasAnyExpandableRowsWithState(true)
                canExpandAll = root.hasAnyExpandableRowsWithState(false)
            }

            onAboutToShow: refreshExpansionActions()

            MenuItem {
                text: qsTr("New notebook")
                onTriggered: root.beginNewNotebook()
            }

            MenuSeparator {}

            MenuItem {
                text: qsTr("Collapse all")
                enabled: pageContextMenu.canCollapseAll
                onTriggered: root.collapseAll()
            }

            MenuItem {
                text: qsTr("Expand all")
                enabled: pageContextMenu.canExpandAll
                onTriggered: root.expandAll()
            }

            MenuSeparator {}

            MenuItem {
                objectName: "pageTreeCopyMenuItem"
                palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
                palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
                text: qsTr("Copy")
                visible: !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: root.canTransferTreeNode(pageContextMenu.targetKind,
                    pageContextMenu.targetKind === "page" ? pageContextMenu.targetPageId : pageContextMenu.targetNotebookId)
                onTriggered: root.copyTreeNode(pageContextMenu.targetKind,
                    pageContextMenu.targetKind === "page" ? pageContextMenu.targetPageId : pageContextMenu.targetNotebookId)
            }

            MenuItem {
                objectName: "pageTreePasteMenuItem"
                palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
                palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
                text: qsTr("Paste")
                visible: !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: !!root._copiedTreeNode && root.canChangeTreeNode(pageContextMenu.targetKind,
                    pageContextMenu.targetKind === "page" ? pageContextMenu.targetPageId : pageContextMenu.targetNotebookId)
                onTriggered: root.pasteTreeNode(pageContextMenu.targetKind,
                    pageContextMenu.targetKind === "page" ? pageContextMenu.targetPageId : pageContextMenu.targetNotebookId)
            }

            MenuItem {
                objectName: "pageTreeMoveMenuItem"
                palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
                palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
                text: pageContextMenu.targetKind === "notebook" ? qsTr("Move notebook to…") : qsTr("Move page to…")
                enabled: root.canChangeTreeNode(pageContextMenu.targetKind,
                    pageContextMenu.targetKind === "page" ? pageContextMenu.targetPageId : pageContextMenu.targetNotebookId)
                onTriggered: root.beginMoveTreeNode(pageContextMenu.targetKind,
                    pageContextMenu.targetKind === "page" ? pageContextMenu.targetPageId : pageContextMenu.targetNotebookId)
            }

            MenuSeparator {}

            MenuItem {
                objectName: "pageTreeReturnToFilesMenuItem"
                text: qsTr("Return to Files")
                visible: pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                onTriggered: DataStore.setFilePagePlacement(pageContextMenu.targetPageId, "", "", 0)
            }

            MenuItem {
                objectName: "pageTreeOpenExternallyMenuItem"
                text: qsTr("Open in default app")
                visible: pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                onTriggered: DataStore.openFilePageExternally(pageContextMenu.targetPageId)
            }

            MenuItem {
                objectName: "pageTreeOpenInNewTabMenuItem"
                text: qsTr("Open in new tab")
                visible: pageContextMenu.targetKind === "page"
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetPageId !== ""
                onTriggered: root.openPageInNewTabRequested(pageContextMenu.targetPageId)
            }

            MenuItem {
                objectName: "pageTreeSharePageMenuItem"
                text: qsTr("Share Page")
                visible: pageContextMenu.targetKind === "page" && !pageContextMenu.targetIsFile && !pageContextMenu.targetIsBuiltIn
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetPageId !== ""
                onTriggered: root.sharePageRequested(pageContextMenu.targetPageId, pageContextMenu.targetTitle)
            }

            MenuItem {
                objectName: "pageTreeShareNotebookMenuItem"
                text: qsTr("Share Notebook")
                visible: pageContextMenu.targetKind === "notebook"
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetNotebookId !== ""
                onTriggered: root.shareNotebookRequested(pageContextMenu.targetNotebookId, pageContextMenu.targetTitle)
            }

            MenuItem {
                objectName: "pageTreeSharedWithPageMenuItem"
                text: qsTr("Shared With…")
                visible: pageContextMenu.targetKind === "page" && !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetPageId !== ""
                onTriggered: root.sharedWithPageRequested(
                                 pageContextMenu.targetPageId,
                                 pageContextMenu.targetTitle)
            }

            MenuItem {
                objectName: "pageTreeSharedWithNotebookMenuItem"
                text: qsTr("Shared With…")
                visible: pageContextMenu.targetKind === "notebook"
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetNotebookId !== ""
                onTriggered: root.sharedWithNotebookRequested(
                                 pageContextMenu.targetNotebookId,
                                 pageContextMenu.targetTitle)
            }

            MenuItem {
                text: pageContextMenu.targetKind === "notebook" ? qsTr("New page in notebook") : qsTr("Add sub-page")
                visible: !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: !pageContextMenu.targetIsBuiltIn
                onTriggered: {
                    if (pageContextMenu.targetKind === "notebook") {
                        root.createPageWithNotebook("", pageContextMenu.targetNotebookId)
                    } else {
                        root.createPage(pageContextMenu.targetPageId)
                    }
                }
            }

            MenuItem {
                text: qsTr("Create Template from Page")
                visible: pageContextMenu.targetKind === "page" && !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetPageId !== ""
                onTriggered: root.createTemplateFromPage(pageContextMenu.targetPageId)
            }

            MenuItem {
                text: qsTr("Create a Subpage from Template")
                visible: pageContextMenu.targetKind === "page" && !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: pageContextMenu.targetPageId !== "" && !pageContextMenu.targetIsBuiltIn
                onTriggered: root.beginCreateSubpageFromTemplate(pageContextMenu.targetPageId)
            }

            MenuSeparator {
                visible: pageContextMenu.targetKind === "page"
                height: visible ? implicitHeight : 0
            }

            MenuItem {
                text: qsTr("Rename")
                visible: !pageContextMenu.targetIsFile
                height: visible ? implicitHeight : 0
                enabled: !pageContextMenu.targetIsBuiltIn
                onTriggered: {
                    if (pageContextMenu.targetKind === "notebook") {
                        root.beginRenameNotebook(pageContextMenu.targetNotebookId, pageContextMenu.targetTitle)
                    } else {
                        root.beginRenamePage(pageContextMenu.targetPageId, pageContextMenu.targetTitle)
                    }
                }
            }

            MenuSeparator {}

            MenuItem {
                visible: !pageContextMenu.targetIsFile || (root.selectedNodeCount() > 1 && root.hasDeletableSelectedItems())
                height: visible ? implicitHeight : 0
                enabled: !pageContextMenu.targetIsBuiltIn || (root.selectedNodeCount() > 1 && root.hasDeletableSelectedItems())
                text: (root.selectedNodeCount() > 1 && root.hasDeletableSelectedItems())
                    ? qsTr("Delete selected items")
                    : (pageContextMenu.targetKind === "notebook" ? qsTr("Delete notebook") : qsTr("Delete"))
                onTriggered: {
                    if (root.selectedNodeCount() > 1 && root.hasDeletableSelectedItems()) {
                        root.deleteSelectedItems()
                        return
                    }
                    if (pageContextMenu.targetKind === "notebook") {
                        root.requestDeleteNotebook(pageContextMenu.targetNotebookId, pageContextMenu.targetTitle)
                        return
                    }

                    if (pageModel.count > 1) {
                        root.deletePage(pageContextMenu.targetPageId)
                    }
                }
            }
        }
    }

    PagePickerDialog {
        id: moveTreePicker
        objectName: "pageTreeMoveDialog"
        parent: Overlay.overlay
        dialogIcon: "📁"
        searchPlaceholderText: qsTr("Search destinations...")
        emptyText: qsTr("No available destinations")
        palette.windowText: ThemeManager.text
        palette.buttonText: ThemeManager.text
        palette.button: ThemeManager.surface
        palette.highlight: ThemeManager.accent

        onPageSelected: function(destinationId, title) {
            const source = root._movingTreeNode
            if (!source) return
            const separator = destinationId.indexOf(":")
            const kind = destinationId.slice(0, separator)
            const id = destinationId.slice(separator + 1)
            const movedId = DataStore.transferTreeNode(source.kind, source.id, kind, id, false)
            if (movedId) {
                root.loadPagesFromStorage()
                root.revealTypeaheadMatch(root.indexOfPageId(movedId))
                root.selectPage(movedId)
            }
        }
        onClosed: root._movingTreeNode = null
    }

    PagePickerDialog {
        id: templatePagePicker
        parent: Overlay.overlay
        visible: false
        dialogTitle: qsTr("Create a Subpage from Template")
        dialogIcon: "📄"
        searchPlaceholderText: qsTr("Search templates...")
        emptyText: qsTr("No templates found")
        onPageSelected: function(pageId, pageTitle) {
            if (!root._pendingTemplateParentPageId || root._pendingTemplateParentPageId === "") {
                return
            }
            root.createPageFromTemplate(root._pendingTemplateParentPageId, "", pageId, {
                initialTitle: pageTitle
            })
            root._pendingTemplateParentPageId = ""
        }
        onClosed: {
            root._pendingTemplateParentPageId = ""
        }
    }
    } // End ColumnLayout

    ThemedDialog {
        id: pageTrashDeleteConfirmation
        objectName: "pageTrashDeleteConfirmation"
        property var targetEntry: ({})
        readonly property int childPages: Math.max(0, (targetEntry.pageCount || 1) - 1)
        title: qsTr("Delete permanently?")
        anchors.centerIn: parent
        modal: true
        width: Math.min(380, root.width - 40)
        onAccepted: DataStore.purgeTrashedPage(targetEntry.pageId || "")

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusMedium
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingLarge

            Text {
                objectName: "pageTrashDeleteMessage"
                Layout.fillWidth: true
                text: pageTrashDeleteConfirmation.childPages > 0
                    ? qsTr("\"%1\" and %n child page(s) will be deleted from this device with their history. This cannot be undone.", "",
                           pageTrashDeleteConfirmation.childPages).arg(pageTrashDeleteConfirmation.targetEntry.title || "")
                    : qsTr("\"%1\" will be deleted from this device with its history. This cannot be undone.")
                          .arg(pageTrashDeleteConfirmation.targetEntry.title || "")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Button {
                    objectName: "pageTrashDeleteCancelButton"
                    Layout.fillWidth: true
                    text: qsTr("Cancel")
                    onClicked: pageTrashDeleteConfirmation.reject()
                }

                Button {
                    objectName: "pageTrashDeleteConfirmButton"
                    Layout.fillWidth: true
                    text: qsTr("Delete permanently")
                    onClicked: pageTrashDeleteConfirmation.accept()
                }
            }
        }
    }

    ThemedDialog {
        id: deleteNotebookDialog
        objectName: "deleteNotebookDialog"
        title: qsTr("Delete notebook?")
        anchors.centerIn: parent
        modal: true
        width: Math.min(360, root.width - 40)

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusMedium
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingLarge

            Text {
                Layout.fillWidth: true
                text: root._pendingDeleteNotebookTitle && root._pendingDeleteNotebookTitle !== ""
                    ? qsTr("Delete \"%1\"?").arg(root._pendingDeleteNotebookTitle)
                    : qsTr("Delete this notebook?")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            SettingsCheckBox {
                id: deleteNotebookDeletePages
                objectName: "deleteNotebookDeletePages"
                text: qsTr("Also move this notebook's pages to Trash")
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Button {
                    objectName: "deleteNotebookCancelButton"
                    Layout.fillWidth: true
                    text: qsTr("Cancel")
                    onClicked: deleteNotebookDialog.close()
                }

                Button {
                    objectName: "deleteNotebookConfirmButton"
                    Layout.fillWidth: true
                    text: qsTr("Delete")

                    background: Rectangle {
                        implicitHeight: 40
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? "#7a2020" : ThemeManager.danger
                    }

                    contentItem: Text {
                        text: parent.text
                        color: "white"
                        font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    onClicked: {
                        if (DataStore && DataStore.deleteNotebook) {
                            DataStore.deleteNotebook(root._pendingDeleteNotebookId, deleteNotebookDeletePages.checked)
                            loadPagesFromStorage()
                            emitPagesChangedSafe()
                        }
                        deleteNotebookDialog.close()
                    }
                }
            }
        }
    }
    
    // Public function to reset pages
    function resetToDefaults() {
        createDefaultPages()
        if (pageModel.count > 0) {
            ensureInitialPage("")
        }
    }

    FrameAnimation {
        running: root._dragActive
        onTriggered: root.stepDragAutoScroll(frameTime)
    }

    // Accent glow on the edge the list is auto-scrolling toward, brightening with speed. It follows the
    // already-eased velocity, so it fades in and out with the scroll itself.
    Item {
        id: autoScrollGlow
        readonly property real strength: Math.min(1, Math.abs(root._autoScrollVelocity) / root._autoScrollMaxSpeed)
        // Sibling of the page tree's layout, laid over the list.
        x: pageList.parent.x + pageList.x
        y: pageList.parent.y + pageList.y
        width: pageList.width
        height: pageList.height
        z: 50
        visible: root._autoScrollVelocity !== 0

        Rectangle {
            objectName: root.objectName + "_autoScrollGlowTop"
            width: parent.width
            height: root._autoScrollZone * 0.9
            opacity: root._autoScrollVelocity < 0 ? Math.sqrt(autoScrollGlow.strength) : 0
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.alpha(ThemeManager.accent, 0.28) }
                GradientStop { position: 1; color: Qt.alpha(ThemeManager.accent, 0) }
            }
        }

        Rectangle {
            objectName: root.objectName + "_autoScrollGlowBottom"
            y: parent.height - height
            width: parent.width
            height: root._autoScrollZone * 0.9
            opacity: root._autoScrollVelocity > 0 ? Math.sqrt(autoScrollGlow.strength) : 0
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.alpha(ThemeManager.accent, 0) }
                GradientStop { position: 1; color: Qt.alpha(ThemeManager.accent, 0.28) }
            }
        }
    }

    // Lifted page chip that follows the pointer during a page drag (see beginPageDrag).
    Rectangle {
        id: dragOverlayChip
        objectName: root.objectName + "_dragOverlayChip"
        visible: root._dragActive
        x: root._dragPointerX - root._dragHotSpotX
        y: root._dragPointerY - root._dragHotSpotY
        z: 1000
        width: root._dragChip.width || 0
        height: root._dragChip.height || 0
        radius: ThemeManager.radiusSmall
        color: ThemeManager.surfaceActive
        border.width: 1
        border.color: ThemeManager.accent

        Drag.active: root._dragActive
        Drag.supportedActions: Qt.MoveAction
        Drag.hotSpot.x: root._dragHotSpotX
        Drag.hotSpot.y: root._dragHotSpotY
        Drag.mimeData: root._draggedPageId !== ""
            ? ({ "application/x-zinc-page": root._draggedPageId })
            : ({})

        Row {
            anchors.fill: parent
            anchors.leftMargin: ThemeManager.spacingSmall
            anchors.rightMargin: ThemeManager.spacingSmall
            spacing: ThemeManager.spacingSmall

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: root._dragChip.icon || ""
                font.pixelSize: root._dragChip.iconPixelSize || ThemeManager.fontSizeNormal
                color: ThemeManager.text
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: root._dragChip.titleWidth || 0
                visible: (root._dragChip.title || "") !== ""
                text: root._dragChip.title || ""
                color: ThemeManager.text
                font.pixelSize: root._dragChip.titlePixelSize || ThemeManager.fontSizeNormal
                elide: Text.ElideRight
                wrapMode: Text.NoWrap
            }
        }
    }
}
