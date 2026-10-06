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

    function loadPage(pageId) {
        if (!pageId || !editorComponent) return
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
                if (root.visible && root.enabled && root.activeEditor === editor && editor.pageId === pageId) {
                    editor.focusContent()
                }
            })
        }
    }

    onVisibleChanged: {
        if (visible && currentPage) loadPage(currentPage.id)
    }
    Component.onCompleted: if (visible && currentPage) loadPage(currentPage.id)
    Component.onDestruction: {
        for (const tabId of Object.keys(entries)) entries[tabId].editor.flushIfDirty()
    }

    function clear() {
        activeEditor = null
        const previous = entries
        entries = ({})
        for (const tabId of Object.keys(previous)) {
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
            editor.flushIfDirty()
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
            if (DataStore.schemaVersion < 0) root.clear()
        }
    }
}
