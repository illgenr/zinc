import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs
import zinc

// A Scheme REPL cell (plan/scheme-repl.md): a code block whose language is "zinc-repl", shown
// with a Run button and an output pane. The input is an ordinary CodeBlock, so it saves and
// edits like one. Session and transcript live in the editor's SchemeReplController, keyed by
// the block ID, and the output placement in the editor's replLayouts, so both survive this
// delegate being recreated. Nothing runs until Run (or Ctrl+Return).
Rectangle {
    id: root
    objectName: "replBlock"

    property string content: ""
    property string codeLanguage: "zinc-repl"
    property string cellId: ""
    property var editor: null
    property int blockIndex: -1
    property bool multiBlockSelectionActive: false
    property bool blockSelected: false

    readonly property var controller: editor && editor.replController ? editor.replController : null
    // What the editor can do for this cell's language (highlighter, completion); re-read when the
    // providers change (a package added or removed).
    readonly property var assistInfo: {
        if (!controller) return ({})
        controller.providers
        return controller.assistInfo(codeLanguage) || ({})
    }
    property bool running: false
    property var entries: []

    // "below", "beside" or "window"; dockedPlacement is where closing the window returns to.
    property string placement: "beside"
    property string dockedPlacement: "beside"
    property real splitRatio: 0.5

    // Where Save Script writes: {kind: "file", path} or {kind: "database", pageId, name}, or {} for
    // none. Device-local: kept in the editor's per-cell layout, never in the block content, the
    // Markdown or sync.
    property var scriptTarget: ({})
    property string scriptError: ""
    readonly property string scriptTargetKind: scriptTarget && scriptTarget.kind ? scriptTarget.kind : ""
    readonly property string scriptPath: scriptTargetKind === "file" ? scriptTarget.path : ""
    readonly property string scriptTargetName: scriptTargetKind === "database" ? (scriptTarget.name || "")
        : scriptTargetKind === "file" ? scriptTarget.path.split(/[\\/]/).pop() : ""
    readonly property bool scriptEditable: !!editor && !editor.readOnly && !editor.isFilePage
    property var scriptDialog: null
    property bool scriptDialogSaves: false
    // The page to replace once the user confirms an existing script's name.
    property string pendingReplacePageId: ""
    property string pendingScriptName: ""
    property string pendingDeletePageId: ""
    property string pendingDeleteName: ""

    readonly property alias inputBlock: input
    readonly property alias textControl: input.textControl
    readonly property alias outputWindow: popout

    signal contentEdited(string newContent)
    signal languageEdited(string newLanguage)
    signal blockFocused()
    signal enterPressed()

    implicitHeight: column.implicitHeight + ThemeManager.spacingSmall * 2
    color: root.blockSelected ? ThemeManager.accentLight : "transparent"
    radius: ThemeManager.radiusSmall

    function refresh() {
        entries = controller && cellId ? controller.transcript(cellId) : []
        running = controller && cellId ? controller.isRunning(cellId) : false
    }

    function loadLayout() {
        const layout = editor && editor.replLayoutFor ? editor.replLayoutFor(cellId) : null
        if (!layout) return
        placement = layout.placement || "beside"
        dockedPlacement = layout.dockedPlacement || "beside"
        splitRatio = layout.splitRatio || 0.5
        scriptTarget = layout.scriptTarget || ({})
    }

    function saveLayout() {
        if (editor && editor.setReplLayout) {
            editor.setReplLayout(cellId, { placement: placement, dockedPlacement: dockedPlacement,
                                           splitRatio: splitRatio, scriptTarget: scriptTarget })
        }
    }

    function setScriptTarget(target) {
        scriptTarget = target || ({})
        saveLayout()
    }

    function fileTarget(path) { return { kind: "file", path: path } }
    function databaseTarget(pageId, name) { return { kind: "database", pageId: pageId, name: name } }

    // Replaces the input with `text` as one edit through the editor's own path.
    function replaceInput(text) {
        const edit = input.textControl
        const current = edit.text
        if (current !== text
                && !controller.replaceRange(edit.textDocument, 0, current.length, current, text)) {
            scriptError = qsTr("Could not replace the cell's text.")
            return false
        }
        return true
    }

    // ---- Files ----

    // Writes the input to pathOrUrl (a path or file:// URL) and remembers it for this cell.
    function saveScriptTo(pathOrUrl) {
        if (!controller) return false
        const result = controller.saveScript(pathOrUrl, input.textControl.text)
        if (!result.ok) {
            scriptError = result.error
            return false
        }
        scriptError = ""
        setScriptTarget(fileTarget(result.path))
        return true
    }

    function loadScriptFrom(pathOrUrl) {
        if (!controller || !scriptEditable) return false
        const result = controller.loadScript(pathOrUrl)
        if (!result.ok) {
            scriptError = result.error
            return false
        }
        if (!replaceInput(result.text)) return false
        scriptError = ""
        setScriptTarget(fileTarget(result.path))
        return true
    }

    function saveScriptToFile() { openScriptDialog(true) }
    function loadScriptFromFile() { if (scriptEditable) openScriptDialog(false) }

    function openScriptDialog(saves) {
        if (!controller) return
        if (!scriptDialog) {
            scriptDialog = Qt.createQmlObject(
                "import QtQuick\n" +
                "import QtQuick.Dialogs\n" +
                "FileDialog {}",
                root,
                "replScriptDialog")
            scriptDialog.accepted.connect(function() {
                if (root.scriptDialogSaves) root.saveScriptTo(root.scriptDialog.selectedFile)
                else root.loadScriptFrom(root.scriptDialog.selectedFile)
            })
        }
        const suffix = controller.defaultScriptSuffix(codeLanguage)
        scriptDialogSaves = saves
        scriptDialog.fileMode = saves ? FileDialog.SaveFile : FileDialog.OpenFile
        scriptDialog.title = saves ? qsTr("Save Script to File") : qsTr("Load Script from File")
        scriptDialog.defaultSuffix = saves ? suffix : ""
        scriptDialog.nameFilters = suffix === "scm"
            ? [qsTr("Scheme files (*.scm *.ss *.sld)"), qsTr("All files (*)")]
            : suffix === "py"
                ? [qsTr("Python files (*.py)"), qsTr("All files (*)")]
                : [qsTr("Text files (*.txt)"), qsTr("All files (*)")]
        scriptDialog.open()
    }

    // ---- Database (the Scripts notebook) ----

    // Saves the input as the script `name`. Returns the controller's result; with `exists` set the
    // name is taken and nothing was written (pass replacePageId to overwrite that script).
    function saveScriptToDatabase(name, replacePageId) {
        if (!controller) return { ok: false }
        const result = controller.saveDatabaseScript(DataStore, name, codeLanguage,
                                                     input.textControl.text, replacePageId || "")
        if (result.ok) {
            scriptError = ""
            setScriptTarget(databaseTarget(result.pageId, result.name))
        } else if (!result.exists && !result.missing) {
            scriptError = result.error
        }
        return result
    }

    function loadScriptFromDatabase(pageId) {
        if (!controller || !scriptEditable) return false
        const result = controller.loadDatabaseScript(DataStore, pageId)
        if (!result.ok) {
            scriptError = result.error
            return false
        }
        if (!replaceInput(result.text)) return false
        scriptError = ""
        setScriptTarget(databaseTarget(result.pageId, result.name))
        return true
    }

    function deleteDatabaseScript(pageId) {
        if (!controller) return false
        const result = controller.deleteDatabaseScript(DataStore, pageId)
        if (!result.ok) {
            scriptError = result.error
            return false
        }
        scriptError = ""
        if (scriptTargetKind === "database" && scriptTarget.pageId === pageId) setScriptTarget({})
        return true
    }

    // ---- Menu actions ----

    // Save Script: to the cell's target; with none (or a script that is gone) asks for a name.
    function saveScript() {
        if (scriptTargetKind === "file") return saveScriptTo(scriptTarget.path)
        if (scriptTargetKind === "database") {
            const result = saveScriptToDatabase(scriptTarget.name, scriptTarget.pageId)
            if (result.ok) return true
            if (!result.missing) return false
            setScriptTarget({})
        }
        saveScriptAs()
        return false
    }

    function saveScriptAs() {
        const dialog = nameDialog.ensure()
        dialog.initialName = scriptTargetKind === "database" ? scriptTarget.name : ""
        dialog.open()
    }

    // The name dialog's OK. A name already in use asks before replacing it.
    function submitScriptName(name) {
        const result = saveScriptToDatabase(name, "")
        if (result.exists) {
            pendingScriptName = result.name
            pendingReplacePageId = result.pageId
            replaceDialog.ensure().open()
            return false
        }
        return !!result.ok
    }

    function confirmReplaceScript() {
        const result = saveScriptToDatabase(pendingScriptName, pendingReplacePageId)
        pendingReplacePageId = ""
        return !!result.ok
    }

    function loadScript() {
        if (!scriptEditable) return
        const dialog = pickerDialog.ensure()
        dialog.scripts = controller.listDatabaseScripts(DataStore)
        dialog.preferredFence = codeLanguage
        dialog.open()
    }

    function deleteScript() {
        const dialog = deletePicker.ensure()
        dialog.scripts = controller.listDatabaseScripts(DataStore)
        dialog.preferredFence = codeLanguage
        dialog.open()
    }

    function requestDeleteScript(pageId, name) {
        pendingDeletePageId = pageId
        pendingDeleteName = name
        deleteConfirm.ensure().open()
    }

    function languageLabel(fence) {
        if (!fence) return ""
        const provider = controller ? controller.providerForFence(fence) : null
        return provider && provider.label ? provider.label : fence
    }

    function setPlacement(next) {
        if (next !== "below" && next !== "beside" && next !== "window") return
        if (next !== "window") dockedPlacement = next
        placement = next
        saveLayout()
    }

    function runInput() {
        if (!controller || running || !cellId) return false
        // The cell's block handle in its editor is the origin of the application API calls the run
        // makes (docs/application-api.md section 13); the controller captures it now.
        const handle = editor && editor.documentHandleForBlock ? editor.documentHandleForBlock(cellId) : ""
        return controller.run(cellId, input.textControl.text, codeLanguage, handle || "")
    }

    function stopRun() {
        if (controller && cellId) controller.stop(cellId)
    }

    function focusCodeStart() { input.focusCodeStart() }
    function openContextMenuAt(x, y) { input.openContextMenuAt(x, y) }

    onCellIdChanged: { loadLayout(); refresh() }
    onControllerChanged: refresh()
    Component.onCompleted: { loadLayout(); refresh() }

    Connections {
        target: root.controller
        function onTranscriptChanged(id) { if (id === root.cellId) root.refresh() }
        function onRunningChanged(id, isRunning) { if (id === root.cellId) root.running = isRunning }
    }

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: ThemeManager.spacingSmall
        spacing: ThemeManager.spacingSmall

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Text {
                //: Title of a Scheme REPL cell in the editor
                text: qsTr("Scheme REPL")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Text {
                // The provider's runtime tag ("Gambit"); the default provider has none.
                readonly property string badge: root.controller
                    ? (root.controller.providerForFence(root.codeLanguage).badge || "") : ""
                visible: badge !== ""
                text: qsTranslate("ReplBlock", badge)
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                font.italic: true
            }

            BusyIndicator {
                visible: root.running
                running: root.running
                Layout.preferredWidth: 18
                Layout.preferredHeight: 18
            }

            Item { Layout.fillWidth: true }

            ReplToolbarButton {
                id: placementButton
                objectName: "replPlacementButton"
                //: Button opening the menu that places a Scheme REPL cell's output (Below, Beside, Pop Out)
                text: qsTr("Layout")
                suffix: " \u25BE" // i18n-ignore: menu arrow
                Accessible.name: qsTr("Output placement")
                onClicked: placementMenu.popup(placementButton, 0, placementButton.height)
                Menu {
                    id: placementMenu
                    objectName: "replPlacementMenu"
                    MenuItem {
                        text: qsTr("Below")
                        checkable: true
                        checked: root.placement === "below"
                        onTriggered: root.setPlacement("below")
                    }
                    MenuItem {
                        text: qsTr("Beside")
                        checkable: true
                        checked: root.placement === "beside"
                        onTriggered: root.setPlacement("beside")
                    }
                    MenuItem {
                        text: qsTr("Pop Out")
                        checkable: true
                        checked: root.placement === "window"
                        onTriggered: root.setPlacement("window")
                    }
                }
            }

            ReplToolbarButton {
                id: scriptButton
                objectName: "replScriptButton"
                //: Button opening the menu that saves a Scheme REPL cell's input as a script or loads one
                text: qsTr("Script")
                suffix: " \u25BE" // i18n-ignore: menu arrow
                Accessible.name: qsTr("Scripts")
                onClicked: scriptMenu.popup(scriptButton, 0, scriptButton.height)
                Menu {
                    id: scriptMenu
                    objectName: "replScriptMenu"
                    MenuItem {
                        objectName: "replScriptFileItem"
                        enabled: false
                        //: Shown in the Script menu when the cell has not been saved to or loaded from a script yet
                        text: root.scriptTargetName !== "" ? root.scriptTargetName : qsTr("Not saved")
                    }
                    MenuItem {
                        objectName: "replSaveScriptItem"
                        //: Script menu item: write the cell's input to the script or file it came from or was last saved to
                        text: qsTr("Save Script")
                        ToolTip.visible: hovered && root.scriptPath !== ""
                        ToolTip.text: root.scriptPath
                        onTriggered: root.saveScript()
                    }
                    MenuItem {
                        objectName: "replSaveScriptAsItem"
                        //: Script menu item: ask for a name and save the cell's input as a script in the database
                        text: qsTr("Save Script As\u2026")
                        enabled: root.scriptEditable
                        onTriggered: root.saveScriptAs()
                    }
                    MenuItem {
                        objectName: "replSaveScriptToFileItem"
                        //: Script menu item: choose a file and write the cell's input to it
                        text: qsTr("Save Script to File\u2026")
                        onTriggered: root.saveScriptToFile()
                    }
                    MenuSeparator {}
                    MenuItem {
                        objectName: "replLoadScriptItem"
                        //: Script menu item: choose a script saved in the database and replace the cell's input with it
                        text: qsTr("Load Script\u2026")
                        enabled: root.scriptEditable
                        onTriggered: root.loadScript()
                    }
                    MenuItem {
                        objectName: "replLoadScriptFromFileItem"
                        //: Script menu item: choose a file and replace the cell's input with its text
                        text: qsTr("Load Script from File\u2026")
                        enabled: root.scriptEditable
                        onTriggered: root.loadScriptFromFile()
                    }
                    MenuSeparator {}
                    MenuItem {
                        objectName: "replDeleteScriptItem"
                        //: Script menu item: choose a script saved in the database and move it to the trash
                        text: qsTr("Delete Script\u2026")
                        onTriggered: root.deleteScript()
                    }
                }
            }

            ReplToolbarButton {
                id: clearButton
                objectName: "replClearButton"
                text: qsTr("Clear")
                enabled: root.entries.length > 0
                onClicked: if (root.controller) root.controller.clearTranscript(root.cellId)
            }

            ReplToolbarButton {
                id: runButton
                objectName: "replRunButton"
                kind: "primary"
                text: root.running ? qsTr("Stop") : qsTr("Run")
                enabled: !!root.controller && (root.controller.available || unavailableNotice.provider.external === true)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: root.running ? qsTr("Stop the running evaluation")
                                           : qsTr("Run the input (Ctrl+Return)")
                onClicked: root.running ? root.stopRun() : root.runInput()
            }
        }

        LazyPopup {
            id: nameDialog
            parentItem: root
            component: Component {
                ThemedDialog {
                    id: dialog
                    objectName: "replScriptNameDialog"
                    property string initialName: ""
                    readonly property alias nameField: nameField
                    parent: Overlay.overlay
                    anchors.centerIn: parent
                    width: Math.min(420, parent ? parent.width - 32 : 420)
                    modal: true
                    title: qsTr("Save Script As")
                    standardButtons: Dialog.Ok | Dialog.Cancel
                    background: Rectangle {
                        color: ThemeManager.surface
                        border.color: ThemeManager.border
                        radius: ThemeManager.radiusMedium
                    }
                    readonly property bool nameUsable: nameField.text.trim() !== ""
                    // OK is only available for a usable (non-empty) name.
                    function updateOk() {
                        const ok = standardButton(Dialog.Ok)
                        if (ok) ok.enabled = nameUsable
                    }
                    onNameUsableChanged: updateOk()
                    onAboutToShow: { nameField.text = initialName; updateOk() }
                    onOpened: { nameField.forceActiveFocus(); nameField.selectAll(); updateOk() }
                    onAccepted: root.submitScriptName(nameField.text)
                    contentItem: ColumnLayout {
                        spacing: ThemeManager.spacingSmall
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Name for the script in the Scripts notebook:")
                            color: ThemeManager.text
                            wrapMode: Text.Wrap
                        }
                        TextField {
                            id: nameField
                            objectName: "replScriptNameField"
                            Layout.fillWidth: true
                            maximumLength: 120
                            color: ThemeManager.text
                            onAccepted: if (dialog.nameUsable) dialog.accept()
                        }
                    }
                }
            }
        }

        LazyPopup {
            id: replaceDialog
            parentItem: root
            component: Component {
                ThemedDialog {
                    objectName: "replScriptReplaceDialog"
                    parent: Overlay.overlay
                    anchors.centerIn: parent
                    width: Math.min(420, parent ? parent.width - 32 : 420)
                    modal: true
                    title: qsTr("Replace Script?")
                    standardButtons: Dialog.Ok | Dialog.Cancel
                    background: Rectangle {
                        color: ThemeManager.surface
                        border.color: ThemeManager.border
                        radius: ThemeManager.radiusMedium
                    }
                    contentItem: Label {
                        text: qsTr("A script named \u201C%1\u201D already exists. Replace it?").arg(root.pendingScriptName)
                        color: ThemeManager.text
                        wrapMode: Text.Wrap
                    }
                    onAccepted: root.confirmReplaceScript()
                    onRejected: root.pendingReplacePageId = ""
                }
            }
        }

        LazyPopup {
            id: pickerDialog
            parentItem: root
            component: Component {
                ReplScriptPicker {
                    objectName: "replScriptPickerDialog"
                    title: qsTr("Load Script")
                    labelForFence: root.languageLabel
                    onChosen: (pageId, name) => root.loadScriptFromDatabase(pageId)
                }
            }
        }

        LazyPopup {
            id: deletePicker
            parentItem: root
            component: Component {
                ReplScriptPicker {
                    objectName: "replDeleteScriptDialog"
                    title: qsTr("Delete Script")
                    labelForFence: root.languageLabel
                    onChosen: (pageId, name) => root.requestDeleteScript(pageId, name)
                }
            }
        }

        LazyPopup {
            id: deleteConfirm
            parentItem: root
            component: Component {
                ThemedDialog {
                    objectName: "replDeleteScriptConfirmDialog"
                    parent: Overlay.overlay
                    anchors.centerIn: parent
                    width: Math.min(420, parent ? parent.width - 32 : 420)
                    modal: true
                    title: qsTr("Delete Script?")
                    standardButtons: Dialog.Ok | Dialog.Cancel
                    background: Rectangle {
                        color: ThemeManager.surface
                        border.color: ThemeManager.border
                        radius: ThemeManager.radiusMedium
                    }
                    contentItem: Label {
                        text: qsTr("Delete script \u201C%1\u201D? It moves to the trash.").arg(root.pendingDeleteName)
                        color: ThemeManager.text
                        wrapMode: Text.Wrap
                    }
                    onAccepted: root.deleteDatabaseScript(root.pendingDeletePageId)
                }
            }
        }

        Text {
            objectName: "replScriptError"
            visible: root.scriptError !== ""
            Layout.fillWidth: true
            text: root.scriptError
            color: ThemeManager.danger
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        // An extension's language that cannot run yet (not trusted, changed since, no interpreter):
        // the cell stays editable and this says why and where to fix it.
        RowLayout {
            id: unavailableNotice
            objectName: "replUnavailableNotice"
            readonly property var provider: {
                if (!root.controller) return ({})
                root.controller.providers  // re-evaluate when providers or their trust change
                return root.controller.providerForFence(root.codeLanguage)
            }
            visible: provider.external === true && provider.available === false
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Text {
                objectName: "replUnavailableText"
                Layout.fillWidth: true
                text: qsTr("%1 cannot run yet: %2").arg(unavailableNotice.provider.label || "")
                          .arg(unavailableNotice.provider.unavailableReason || "")
                color: ThemeManager.danger
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            ReplToolbarButton {
                objectName: "replOpenSettingsButton"
                text: qsTr("Open Settings")
                onClicked: if (root.editor && root.editor.extensionSettingsRequested) root.editor.extensionSettingsRequested()
            }
        }

        Item {
            id: body
            Layout.fillWidth: true
            readonly property real handleWidth: 8
            readonly property bool beside: root.placement === "beside"
            readonly property real inputWidth: beside
                ? Math.max(120, Math.min(width - 120 - handleWidth, (width - handleWidth) * root.splitRatio))
                : width
            implicitHeight: beside
                ? Math.max(input.implicitHeight, 160)
                : input.implicitHeight + (root.placement === "below"
                                              ? ThemeManager.spacingSmall + dockedOutput.implicitHeight : 0)

            CodeBlock {
                id: input
                objectName: "replInput"
                x: 0
                y: 0
                width: body.inputWidth
                height: body.beside ? body.height : implicitHeight
                content: root.content
                codeLanguage: root.codeLanguage
                editor: root.editor
                blockIndex: root.blockIndex
                multiBlockSelectionActive: root.multiBlockSelectionActive
                blockSelected: root.blockSelected
                runnable: true
                assistController: root.controller
                assistCellId: root.cellId
                assistFence: root.codeLanguage
                highlightLanguage: root.assistInfo.highlighter || ""
                //: Placeholder of a Scheme REPL cell's input
                placeholderText: qsTr("; Scheme, e.g. (define radius 3)")
                onContentEdited: (text) => root.contentEdited(text)
                onLanguageEdited: (language) => root.languageEdited(language)
                onEnterPressed: root.enterPressed()
                onBlockFocused: root.blockFocused()
                onRunRequested: root.runInput()
            }

            MouseArea {
                id: splitHandle
                objectName: "replSplitHandle"
                visible: body.beside
                x: input.width
                width: body.handleWidth
                height: body.height
                cursorShape: Qt.SplitHCursor
                preventStealing: true
                onPositionChanged: function(mouse) {
                    if (!pressed) return
                    const px = mapToItem(body, mouse.x, 0).x
                    root.splitRatio = Math.max(0.15, Math.min(0.85, px / Math.max(1, body.width - body.handleWidth)))
                }
                onReleased: root.saveLayout()
                Rectangle {
                    anchors.centerIn: parent
                    width: 2
                    height: Math.min(parent.height, 40)
                    radius: 1
                    color: splitHandle.containsMouse || splitHandle.pressed ? ThemeManager.accent : ThemeManager.border
                }
                hoverEnabled: true
            }

            ReplOutputPane {
                id: dockedOutput
                objectName: "replDockedOutput"
                visible: root.placement !== "window"
                x: body.beside ? input.width + body.handleWidth : 0
                y: body.beside ? 0 : input.height + ThemeManager.spacingSmall
                width: body.beside ? body.width - x : body.width
                height: body.beside ? body.height : implicitHeight
                entries: root.entries
                running: root.running
                onFocusInputRequested: input.textControl.forceActiveFocus()
                onNewBlockRequested: root.enterPressed()
            }
        }
    }

    Window {
        id: popout
        objectName: "replOutputWindow"
        visible: root.placement === "window" && root.cellId.length > 0
        transientParent: root.Window.window
        //: Title of the pop-out window showing a Scheme REPL cell's output
        title: qsTr("Scheme output")
        width: 560
        height: 380
        color: ThemeManager.background
        // Closing docks the output again. The binding above hides the window; letting the close
        // go through would set visible imperatively and break that binding for the next Pop Out.
        onClosing: function(close) {
            close.accepted = false
            root.setPlacement(root.dockedPlacement)
        }

        ReplOutputPane {
            objectName: "replWindowOutput"
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingSmall
            entries: root.entries
            running: root.running
            onFocusInputRequested: input.textControl.forceActiveFocus()
            onNewBlockRequested: root.enterPressed()
        }
    }
}
