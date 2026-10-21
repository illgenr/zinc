import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import zinc
import "components"
import "components/Placeholders.js" as Placeholders

ApplicationWindow {
    id: root
    width: 1100
    height: 760
    visible: true
    title: qsTr("Zinc Workspace Preview")
    color: ThemeManager.background
    palette.window: ThemeManager.background
    palette.windowText: ThemeManager.text
    palette.base: ThemeManager.surface
    palette.text: ThemeManager.text
    palette.button: ThemeManager.surface
    palette.buttonText: ThemeManager.text
    palette.highlight: ThemeManager.accent
    property string currentPageId: ""
    property string lastError: typeof workspaceStartupError !== "undefined" ? workspaceStartupError : ""
    property bool showEditor: false
    property bool titleDirty: false
    property bool loadingPage: false
    readonly property bool active: DataStore.schemaVersion >= 0
    readonly property bool narrow: width < 700

    function flushEditor() {
        if (!tree.commitInlineEdit()) return false
        if (!saveTitle()) return false
        return editor.flushIfDirty()
    }
    function saveTitle() {
        if (!titleDirty) return true
        if (!DataStore.renamePage(currentPageId, editor.pageTitle)) return false
        titleDirty = false
        return true
    }
    function resetEditor() {
        currentPageId = ""
        editor.clearPage()
        editor.cursorStates = ({})
        showEditor = false
        titleDirty = false
    }
    function selectNote(pageId, startup) {
        if (!flushEditor()) return false
        const page = DataStore.getPage(pageId)
        if (!page || !page.pageId) return false
        const cursor = startup ? DataStore.resolveStartupCursorHint(pageId) : DataStore.lastViewedCursor()
        loadingPage = true
        currentPageId = pageId
        if (cursor.pageId === pageId && cursor.cursorPos >= 0) {
            editor.cursorStates[JSON.stringify([editor.cursorTabId, pageId, "block"])] = {
                index: cursor.blockIndex, pos: cursor.cursorPos
            }
        }
        editor.pageTitle = page.title
        editor.loadPage(pageId)
        tree.selectedPageId = pageId
        DataStore.setLastViewedPageId(pageId)
        showEditor = true
        loadingPage = false
        editor.focusContent()
        return true
    }
    function openWorkspace(folder) {
        lastError = ""
        if (!flushEditor()) return false
        loadingPage = true
        const opened = DataStore.openAndRememberWorkspace(folder)
        if (!opened) { loadingPage = false; return false }
        resetEditor()
        loadingPage = false
        const pageId = DataStore.resolveStartupPageId(DataStore.getAllPages())
        if (pageId) selectNote(pageId, true)
        return true
    }
    function closeWorkspace() {
        lastError = ""
        if (!flushEditor()) return false
        loadingPage = true
        const closed = DataStore.closeAndRememberWorkspace()
        if (!closed) { loadingPage = false; return false }
        resetEditor()
        loadingPage = false
        return true
    }
    function createNote() {
        if (!active || !flushEditor()) return
        const pageId = DataStore.createPage(Placeholders.untitledPage, "", "", 0, 0)
        if (pageId) selectNote(pageId)
    }
    Component.onCompleted: {
        if (active) {
            const pageId = DataStore.resolveStartupPageId(DataStore.getAllPages())
            if (pageId) selectNote(pageId, true)
        }
    }
    onClosing: close => { close.accepted = flushEditor() && DataStore.capturePageHistory() }
    Connections {
        target: DataStore
        function onError(message) { root.lastError = message }
    }
    FolderDialog {
        id: picker
        title: qsTr("Open Workspace")
        onAccepted: root.openWorkspace(selectedFolder)
    }
    Column {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8
        Label {
            width: parent.width
            text: root.active ? DataStore.workspaceFolder.toString() : qsTr("No workspace open")
            color: ThemeManager.text
            wrapMode: Text.WrapAnywhere
        }
        Label {
            width: parent.width
            text: qsTr("Workspace preview · Local notes only · Sync and external documents are pending")
            color: ThemeManager.textSecondary
            wrapMode: Text.Wrap
        }
        Flow {
            id: actions
            width: parent.width
            spacing: 8
            Button { text: qsTr("Open Workspace…"); onClicked: picker.open() }
            Button { text: qsTr("Close Workspace"); enabled: root.active; onClicked: root.closeWorkspace() }
            Button { text: qsTr("New Note"); enabled: root.active; onClicked: root.createNote() }
            Button { text: qsTr("Pages"); visible: root.narrow && root.showEditor; onClicked: root.showEditor = false }
        }
        Label {
            id: errorLabel
            objectName: "workspaceErrorLabel"
            width: parent.width
            visible: text.length > 0
            text: root.lastError
            color: ThemeManager.danger
            wrapMode: Text.Wrap
        }
        Flow {
            width: parent.width
            height: parent.height - y
            PageTree {
                id: tree
                width: root.narrow ? parent.width : Math.min(300, parent.width / 3)
                height: parent.height
                visible: root.active && (!root.narrow || !root.showEditor)
                onPageSelected: (pageId, title) => root.selectNote(pageId)
                onPageActivatedByKeyboard: (pageId, title) => root.selectNote(pageId)
            }
            Item {
                width: root.narrow || !root.active ? parent.width : parent.width - tree.width
                height: parent.height
                visible: !root.narrow || root.showEditor || !root.active
                Label {
                    anchors.centerIn: parent
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: ThemeManager.textSecondary
                    visible: !root.currentPageId
                    text: root.active ? qsTr("Create or select a note.") : qsTr("Open a folder to create or resume a workspace.")
                }
                BlockEditor {
                    id: editor
                    objectName: "workspacePreviewEditor"
                    anchors.fill: parent
                    visible: root.currentPageId.length > 0
                    onTitleEdited: newTitle => {
                        if (!root.currentPageId || root.loadingPage) return
                        editor.pageTitle = newTitle
                        root.titleDirty = true
                        root.saveTitle()
                    }
                    onCursorMoved: (blockIndex, cursorPos) => {
                        if (!root.loadingPage && root.currentPageId && cursorPos >= 0)
                            DataStore.setLastViewedCursor(root.currentPageId, blockIndex, cursorPos)
                    }
                }
            }
        }
    }
}
