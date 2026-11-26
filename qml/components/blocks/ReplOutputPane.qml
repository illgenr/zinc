import QtQuick
import QtQuick.Controls
import zinc
import "ReplTranscript.js" as ReplTranscript

// Selectable, read-only view of one Scheme REPL transcript. ReplBlock shows it docked or in its
// pop-out window; every placement reads the same SchemeReplController entries.
Rectangle {
    id: root
    objectName: "replOutputPane"

    property var entries: []
    property bool running: false
    // Docked below the input the pane grows with its content up to this height.
    property real maxContentHeight: 240

    readonly property alias textControl: outputText

    // Follows the text's height one event later: the text wraps to the pane's width, and the
    // block's layout changes that width while it lays out the pane's height.
    property real _textHeight: 0
    implicitHeight: Math.min(_textHeight, maxContentHeight) + ThemeManager.spacingSmall * 2
    function _updateTextHeight() { _textHeight = Math.max(outputText.implicitHeight, placeholder.implicitHeight) }
    color: ThemeManager.surface
    border.width: 1
    border.color: ThemeManager.codeBorder
    radius: ThemeManager.radiusSmall

    function scrollToEnd() {
        Qt.callLater(() => { flick.contentY = Math.max(0, flick.contentHeight - flick.height) })
    }

    onEntriesChanged: scrollToEnd()

    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: ThemeManager.spacingSmall
        contentWidth: width
        contentHeight: outputText.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        TextEdit {
            id: outputText
            objectName: "replOutputText"
            width: flick.width
            readOnly: true
            selectByMouse: true
            selectByKeyboard: true
            persistentSelection: true
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.RichText
            font.family: ThemeManager.monoFontFamily
            font.pixelSize: ThemeManager.fontSizeSmall
            color: ThemeManager.text
            onImplicitHeightChanged: Qt.callLater(root._updateTextHeight)
            Component.onCompleted: Qt.callLater(root._updateTextHeight)
            text: ReplTranscript.toRichText(root.entries, {
                text: ThemeManager.text.toString(),
                muted: ThemeManager.textSecondary.toString(),
                value: ThemeManager.accent.toString(),
                error: ThemeManager.danger.toString()
            })

            Text {
                id: placeholder
                visible: root.entries.length === 0
                text: root.running ? qsTr("Running…")
                                   : qsTr("Run the input (Ctrl+Return) to see its output here.")
                color: ThemeManager.textPlaceholder
                font: outputText.font
                width: parent.width
                wrapMode: Text.Wrap
            }
        }
    }
}
