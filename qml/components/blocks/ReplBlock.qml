import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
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
    property bool running: false
    property var entries: []

    // "below", "beside" or "window"; dockedPlacement is where closing the window returns to.
    property string placement: "beside"
    property string dockedPlacement: "beside"
    property real splitRatio: 0.5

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
    }

    function saveLayout() {
        if (editor && editor.setReplLayout) {
            editor.setReplLayout(cellId, { placement: placement, dockedPlacement: dockedPlacement,
                                           splitRatio: splitRatio })
        }
    }

    function setPlacement(next) {
        if (next !== "below" && next !== "beside" && next !== "window") return
        if (next !== "window") dockedPlacement = next
        placement = next
        saveLayout()
    }

    function runInput() {
        if (!controller || running || !cellId) return false
        return controller.run(cellId, input.textControl.text, codeLanguage)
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
                visible: root.codeLanguage === "zinc-repl-gambit"
                //: Label of a Scheme REPL cell that runs on the experimental Gambit runtime
                text: qsTr("Gambit")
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
                enabled: !!root.controller && root.controller.available
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: root.running ? qsTr("Stop the running evaluation")
                                           : qsTr("Run the input (Ctrl+Return)")
                onClicked: root.running ? root.stopRun() : root.runInput()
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
        }
    }
}
