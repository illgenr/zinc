import QtQuick
import zinc

Item {
    id: root
    property var tabs: []
    property string activeTabId: ""
    property var currentPage: null
    property Component editorComponent
    property var activeEditor: null
    property var entries: ({})
    property bool workspaceChanging: false
    property bool startupWarmupEnabled: false
    property bool startupFrameRendered: false
    property var warmupQueue: []
    property var warmupIncubator: null
    property string warmupTabId: ""

    Connections {
        target: root.Window.window
        enabled: root.startupWarmupEnabled && root.visible && root.enabled
        function onFrameSwapped() {
            if (root.startupFrameRendered || !root.activeEditor) return
            root.startupFrameRendered = true
            root.warmupQueue = root.tabs.filter(tab => tab.pageId && !root.entries[tab.tabId])
            warmupTimer.start()
        }
    }

    Timer {
        id: warmupTimer
        interval: 32
        onTriggered: root.warmNextTab()
    }

    function warmNextTab() {
        if (!startupWarmupEnabled || !visible || !enabled || warmupIncubator || warmupQueue.length === 0) return
        const tab = warmupQueue[0]
        warmupQueue = warmupQueue.slice(1)
        const stillOpen = tabs.some(open => open.tabId === tab.tabId && open.pageId === tab.pageId)
        const page = stillOpen && !entries[tab.tabId] ? DataStore.getPage(tab.pageId) : null
        if (!page || !page.pageId) {
            if (warmupQueue.length > 0) warmupTimer.start()
            return
        }
        const originalEntries = entries
        const incubator = editorComponent.incubateObject(root, {
            cursorTabId: tab.tabId,
            tabPage: Object.assign({}, page, { id: tab.pageId }),
            visible: false, enabled: false
        }, Qt.Asynchronous)
        warmupIncubator = incubator
        warmupTabId = tab.tabId
        const finish = function(status) {
            if (status !== Component.Ready && status !== Component.Error) return
            if (status === Component.Ready) {
                const open = root.tabs.some(item => item.tabId === tab.tabId && item.pageId === tab.pageId)
                if (root.entries === originalEntries && open && !root.entries[tab.tabId]) {
                    root.entries[tab.tabId] = { editor: incubator.object, stale: false }
                    incubator.object.loadPage(tab.pageId)
                } else {
                    incubator.object.destroy()
                }
            }
            if (root.warmupIncubator === incubator) {
                root.warmupIncubator = null
                root.warmupTabId = ""
                if (root.warmupQueue.length > 0) warmupTimer.start()
            }
        }
        if (incubator.status === Component.Loading) incubator.onStatusChanged = finish
        else finish(incubator.status)
    }

    function loadPage(pageId) {
        if (!pageId || !editorComponent) return
        if (warmupIncubator && warmupTabId === activeTabId) warmupIncubator.forceCompletion()
        let entry = entries[activeTabId]
        if (!entry) {
            entry = {
                editor: editorComponent.createObject(root, {
                    cursorTabId: activeTabId, tabPage: currentPage,
                    visible: false, enabled: false
                }),
                stale: false
            }
            entries[activeTabId] = entry
        }
        const needsFocus = activeEditor !== entry.editor || !entry.editor.activeFocus
        if (activeEditor && activeEditor !== entry.editor) {
            activeEditor.flushIfDirty()
            activeEditor.visible = false
            activeEditor.enabled = false
        }
        activeEditor = entry.editor
        activeEditor.tabPage = currentPage
        activeEditor.enabled = true
        activeEditor.visible = true
        if (activeEditor.pageId !== pageId ||
            (entry.stale && !activeEditor.dirty &&
             activeEditor.lastSavedMarkdown !== DataStore.getPageContentMarkdown(pageId))) {
            activeEditor.loadPage(pageId)
        }
        if (!activeEditor.dirty) entry.stale = false
        if (needsFocus) {
            const editor = activeEditor
            Qt.callLater(() => {
                if (root && editor && root.visible && root.enabled && root.activeEditor === editor && editor.pageId === pageId) {
                    editor.focusContent()
                }
            })
        }
    }

    onVisibleChanged: {
        if (visible && currentPage) loadPage(currentPage.id)
        if (visible && startupFrameRendered && warmupQueue.length > 0) warmupTimer.start()
    }
    Component.onCompleted: if (visible && currentPage) loadPage(currentPage.id)
    Component.onDestruction: {
        for (const tabId of Object.keys(entries)) entries[tabId].editor.flushIfDirty()
    }

    function flushAll() {
        for (const tabId of Object.keys(entries)) {
            if (!entries[tabId].editor.flushIfDirty()) return false
        }
        return true
    }

    function release() {
        if (!flushAll()) return false
        clear()
        return true
    }

    function clear() {
        warmupTimer.stop()
        warmupQueue = []
        warmupIncubator = null
        warmupTabId = ""
        startupFrameRendered = false
        activeEditor = null
        const previous = entries
        entries = ({})
        for (const tabId of Object.keys(previous)) {
            if (previous[tabId].editor.releaseReplSessions) previous[tabId].editor.releaseReplSessions()
            previous[tabId].editor.clearPage()
            previous[tabId].editor.visible = false
            previous[tabId].editor.enabled = false
            previous[tabId].editor.destroy()
        }
    }

    onCurrentPageChanged: {
        if (!currentPage) {
            clear()
        } else if (activeEditor && activeEditor.cursorTabId === activeTabId &&
                   activeEditor.pageId === currentPage.id) {
            activeEditor.tabPage = currentPage
        }
    }

    onTabsChanged: {
        const openIds = (tabs || []).map(tab => tab.tabId)
        for (const tabId of Object.keys(entries)) {
            if (openIds.indexOf(tabId) >= 0) continue
            const editor = entries[tabId].editor
            if (!editor.flushIfDirty()) continue
            // Not released here: a tab popped out or moved keeps its tab ID and its REPL sessions;
            // Main.qml releases the sessions of tabs that are really closed.
            if (editor === activeEditor) activeEditor = null
            delete entries[tabId]
            editor.visible = false
            editor.enabled = false
            editor.destroy()
        }
    }

    Connections {
        target: DataStore
        function onPageContentChanged(pageId) {
            const affected = Object.keys(root.entries).map(tabId => root.entries[tabId])
                .filter(entry => entry.editor.pageId === pageId)
            if (affected.length === 0) return
            const markdown = DataStore.getPageContentMarkdown(pageId)
            for (const entry of affected) {
                if (entry.editor.lastSavedMarkdown !== markdown) entry.stale = true
            }
        }
        function onSchemaVersionChanged() {
            if (!root.workspaceChanging && DataStore.schemaVersion < 0) root.clear()
        }
    }
}
