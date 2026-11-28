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
    readonly property alias flickable: flick
    readonly property alias contextMenu: outputMenu

    // Tab returns to the cell's input; Return asks for a new block below the cell.
    signal focusInputRequested()
    signal newBlockRequested()

    function copySelection() {
        if (outputText.selectedText.length > 0) outputText.copy()
    }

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

    // Scrolls the nearest enclosing Flickable (the page) by dy pixels; false when none can move.
    function _scrollOuter(dy) {
        let item = root.parent
        while (item && !("contentY" in item && "contentHeight" in item)) item = item.parent
        if (!item) return false
        const maxY = Math.max(0, item.contentHeight - item.height)
        const next = Math.max(0, Math.min(maxY, item.contentY - dy))
        if (next === item.contentY) return false
        item.contentY = next
        return true
    }

    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: ThemeManager.spacingSmall
        contentWidth: width
        contentHeight: outputText.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        // A Flickable swallows every wheel event, even at its ends, so the page behind it would
        // never scroll. On desktop the WheelHandler below does the wheel scrolling (and mouse
        // selection would fight a drag-flick anyway); touch platforms keep flicking.
        interactive: Qt.platform.os === "android" || Qt.platform.os === "ios"
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        // The wheel belongs to the output while it can still move in that direction; at its top or
        // bottom (or when nothing overflows) it is left unaccepted so the page scrolls instead.
        // Flickable alone also lets the event reach the page, so both would scroll at once.
        WheelHandler {
            id: wheelHandler
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y / 120 * 60
                const maxY = Math.max(0, flick.contentHeight - flick.height)
                const canScroll = dy > 0 ? flick.contentY > 0 : flick.contentY < maxY
                if (dy === 0) {
                    event.accepted = false
                    return
                }
                if (!canScroll) {
                    // A handler cannot hand the event on, so scroll the page ourselves.
                    event.accepted = root._scrollOuter(dy)
                    return
                }
                flick.contentY = Math.max(0, Math.min(maxY, flick.contentY - dy))
                event.accepted = true
            }
        }

        function ensureCursorVisible() {
            const r = outputText.cursorRectangle
            if (r.y < contentY) contentY = r.y
            else if (r.y + r.height > contentY + height) contentY = r.y + r.height - height
        }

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
            onCursorRectangleChanged: flick.ensureCursorVisible()
            onImplicitHeightChanged: Qt.callLater(root._updateTextHeight)
            Component.onCompleted: Qt.callLater(root._updateTextHeight)
            text: ReplTranscript.toRichText(root.entries, {
                text: ThemeManager.text.toString(),
                muted: ThemeManager.textSecondary.toString(),
                value: ThemeManager.accent.toString(),
                error: ThemeManager.danger.toString()
            })

            Keys.onTabPressed: function(event) { event.accepted = true; root.focusInputRequested() }
            Keys.onBacktabPressed: function(event) { event.accepted = true; root.focusInputRequested() }
            Keys.onReturnPressed: function(event) { event.accepted = true; root.newBlockRequested() }
            Keys.onEnterPressed: function(event) { event.accepted = true; root.newBlockRequested() }
            Keys.onPressed: function(event) {
                const shift = (event.modifiers & Qt.ShiftModifier) !== 0
                if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                    const dir = event.key === Qt.Key_PageUp ? -1 : 1
                    const anchor = selectionStart === selectionEnd ? cursorPosition
                        : (cursorPosition === selectionEnd ? selectionStart : selectionEnd)
                    const r = cursorRectangle
                    const target = positionAt(r.x, Math.max(0, r.y + dir * flick.height))
                    if (shift) select(anchor, target)
                    else cursorPosition = target
                    event.accepted = true
                    return
                }
                // Plain typing must not reach the page; shortcuts (Ctrl+C, Ctrl+A) stay with the text.
                if (event.text.length > 0 && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
                        && event.key !== Qt.Key_Escape)
                    event.accepted = true
            }

            // Right-click opens the menu without touching the selection (the text ignores the
            // press, the handler only reads it).
            TapHandler {
                acceptedButtons: Qt.RightButton
                gesturePolicy: TapHandler.WithinBounds
                onTapped: function(point) { outputMenu.popup(point.position.x, point.position.y) }
            }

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

    Menu {
        id: outputMenu
        objectName: "replOutputMenu"
        MenuItem {
            objectName: "replOutputCopyItem"
            text: qsTr("Copy")
            enabled: outputText.selectedText.length > 0
            onTriggered: root.copySelection()
        }
        MenuItem {
            objectName: "replOutputSelectAllItem"
            text: qsTr("Select All")
            enabled: outputText.length > 0
            onTriggered: outputText.selectAll()
        }
    }
}
