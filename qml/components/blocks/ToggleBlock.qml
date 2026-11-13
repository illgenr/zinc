import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "ImeGuard.js" as ImeGuard
import "ToggleContent.js" as ToggleContent

Item {
    id: root
    
    property string content: ""
    property bool isCollapsed: true
    property var editor: null
    property int blockIndex: -1
    property bool multiBlockSelectionActive: false
    
    signal contentEdited(string newContent)
    signal enterPressed()
    signal collapseToggled()
    signal blockFocused()

    property var inlineRuns: []
    property var typingAttrs: ({})
    readonly property bool _mobilePlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"

    property string _lastAppliedMarkup: ""
    property string _lastPlainText: ""
    property bool _syncingFromModel: false
    // The plain-text body after the summary line (see ToggleContent.js); shown when expanded.
    property string _body: ""
    readonly property bool _bodyVisible: !root.isCollapsed
                                         && (root._body !== "" || textEdit.activeFocus || bodyEdit.activeFocus)

    function _syncFromMarkup() {
        if (root._syncingFromModel) return
        const body = ToggleContent.bodyOf(root.content)
        if (body !== root._body) {
            root._syncingFromModel = true
            root._body = body
            if (bodyEdit.text !== body) bodyEdit.text = body
            root._syncingFromModel = false
        }
        const markup = ToggleContent.summaryOf(root.content)
        if (markup === root._lastAppliedMarkup) return
        root._syncingFromModel = true
        const parsed = InlineRichText.parse(markup, DataStore.pageTitles)
        const plain = parsed && ("text" in parsed) ? (parsed.text || "") : ""
        root.inlineRuns = parsed && ("runs" in parsed) ? (parsed.runs || []) : []
        root._lastAppliedMarkup = markup
        const cursorPos = textEdit.cursorPosition
        const wasAtEnd = cursorPos === textEdit.text.length
        const textChanged = textEdit.text !== plain
        root._lastPlainText = plain
        if (textEdit.text !== plain) textEdit.text = plain
        if (textChanged) textEdit.cursorPosition = wasAtEnd ? plain.length : Math.min(cursorPos, plain.length)
        root._syncingFromModel = false
    }

    Connections {
        target: DataStore
        function onPageTitlesChanged() {
            root._lastAppliedMarkup = ""
            root._syncFromMarkup()
        }
    }

    onContentChanged: _syncFromMarkup()
    Component.onCompleted: _syncFromMarkup()

    function openContextMenuAt(localX, localY) {
        if (root.editor && root.editor.openTextContextMenuForBlock) {
            root.editor.openTextContextMenuForBlock(root.blockIndex, textEdit, localX, localY)
        }
    }
    
    HoverHandler { id: hoverHandler }

    implicitHeight: Math.max(columnLayout.implicitHeight + ThemeManager.spacingSmall * 2, 32)

    ColumnLayout {
        id: columnLayout
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: ThemeManager.spacingSmall
        spacing: ThemeManager.spacingTiny

    RowLayout {
        id: rowLayout
        Layout.fillWidth: true
        spacing: ThemeManager.spacingSmall
        
        // Toggle arrow
        Text {
            text: isCollapsed ? "▶" : "▼"
            color: ThemeManager.textSecondary
            font.pixelSize: 10
            
            MouseArea {
                anchors.fill: parent
                anchors.margins: -4
                cursorShape: Qt.PointingHandCursor
                onClicked: root.collapseToggled()
            }
        }
        
        // Summary text
	        TextEdit {
	            id: textEdit
            
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            
	            text: root._lastPlainText
	            color: ThemeManager.text
	            font.family: ThemeManager.fontFamily
	            font.pixelSize: ThemeManager.fontSizeNormal
	            wrapMode: TextEdit.Wrap
	            selectByMouse: true
	            persistentSelection: true

                TapHandler {
                    enabled: !root._mobilePlatform
                    acceptedButtons: Qt.RightButton
                    onTapped: function(eventPoint) {
                        root.openContextMenuAt(eventPoint.position.x, eventPoint.position.y)
                    }
                }

                TapHandler {
                    enabled: root._mobilePlatform
                    acceptedButtons: Qt.LeftButton
                    longPressThreshold: 900
                    onLongPressed: function(eventPoint) {
                        root.openContextMenuAt(eventPoint.position.x, eventPoint.position.y)
                    }
                }

                SpellCheckHighlighter {
                    spellCheckEnabled: GeneralPreferences.spellCheckEnabled && PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
                    spellingColor: ThemeManager.danger
                    document: textEdit.textDocument
                    runs: root.inlineRuns
                }
            
            // Placeholder
            Text {
                anchors.fill: parent
                text: qsTr("Toggle")
                color: ThemeManager.textPlaceholder
                font: parent.font
                visible: parent.text.length === 0 && !parent.activeFocus
            }
            
	            onTextChanged: {
	                if (root._syncingFromModel) return
	                const before = root._lastPlainText
	                const after = text
	                if (before !== after) {
	                    const reconciled = InlineRichText.reconcileTextChange(before,
	                                                                         after,
	                                                                         root.inlineRuns || [],
	                                                                         root.typingAttrs || ({}),
	                                                                         cursorPosition)
	                    root.inlineRuns = reconciled && ("runs" in reconciled) ? (reconciled.runs || []) : (root.inlineRuns || [])
	                    root.typingAttrs = reconciled && ("typingAttrs" in reconciled) ? (reconciled.typingAttrs || ({})) : (root.typingAttrs || ({}))
	                    root._lastPlainText = after
	                    const markup = InlineRichText.serialize(after, root.inlineRuns || [])
	                    root._lastAppliedMarkup = markup
	                    root.contentEdited(ToggleContent.compose(markup, root._body))
	                }
	            }
            
	            onActiveFocusChanged: {
	                if (activeFocus) {
	                    root.blockFocused()
	                }
	            }

                onCursorPositionChanged: {
                    if (root._syncingFromModel) return
                    root.typingAttrs = InlineRichText.attrsAt(root.inlineRuns || [], cursorPosition)
                }
                Keys.onReturnPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                event.accepted = true
                root.enterPressed()
            }

                Keys.onPressed: function(event) {
                    if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                        event.accepted = true
                        return
                    }
                    if ((event.modifiers & Qt.ShiftModifier) && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                    if (root.editor && root.editor.handleEditorKeyEvent && root.editor.handleEditorKeyEvent(event)) {
                        event.accepted = true
                    }
                        return
                    }
                if (root.editor && root.editor.handleEditorKeyEvent && root.editor.handleEditorKeyEvent(event)) {
                    return
                }
                if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_C && root.multiBlockSelectionActive && root.editor) {
                    event.accepted = true
                    root.editor.copyCrossBlockSelectionToClipboard()
                } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_V && root.editor) {
                    if (root.editor.pasteFromClipboard(root.blockIndex)) {
                        event.accepted = true
                    }
                }
            }
        }

        // Deletes a toggle that has a body, such as a chat reply's reasoning. Shown on hover,
        // or while the toggle has focus on touch screens.
        ToolButton {
            id: deleteButton
            objectName: "toggleDeleteButton"
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 22
            Layout.preferredHeight: 22
            padding: 0
            visible: root._body.trim() !== ""
            opacity: hoverHandler.hovered || hovered || textEdit.activeFocus || bodyEdit.activeFocus ? 1 : 0
            enabled: opacity > 0
            focusPolicy: Qt.NoFocus
            text: "×" // i18n-ignore: icon glyph
            Accessible.name: qsTr("Delete toggle")
            ToolTip.visible: hovered && !root._mobilePlatform
            ToolTip.delay: 500
            ToolTip.text: qsTr("Delete toggle")
            onClicked: if (root.editor && root.editor.deleteBlockAndFocusAt) root.editor.deleteBlockAndFocusAt(root.blockIndex)

            contentItem: Text {
                text: deleteButton.text
                color: deleteButton.hovered ? ThemeManager.danger : ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal + 2
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: ThemeManager.radiusSmall
                color: deleteButton.hovered ? ThemeManager.surfaceHover : "transparent"
            }
        }
    }

    TextEdit {
        id: bodyEdit
        objectName: "toggleBody"
        Layout.fillWidth: true
        // Lines up with the summary text, past the arrow.
        Layout.leftMargin: 10 + ThemeManager.spacingSmall
        visible: root._bodyVisible
        textFormat: TextEdit.PlainText
        color: ThemeManager.textSecondary
        font.family: ThemeManager.fontFamily
        font.pixelSize: ThemeManager.fontSizeNormal
        wrapMode: TextEdit.Wrap
        selectByMouse: true

        Text {
            anchors.fill: parent
            //: Placeholder for the hidden text inside an expanded toggle block
            text: qsTr("Toggle content")
            color: ThemeManager.textPlaceholder
            font: parent.font
            visible: parent.text.length === 0 && !parent.activeFocus
        }

        onActiveFocusChanged: if (activeFocus) root.blockFocused()
        onTextChanged: {
            if (root._syncingFromModel || text === root._body) return
            root._body = text
            root.contentEdited(ToggleContent.compose(root._lastAppliedMarkup, text))
        }
        Keys.onPressed: function(event) {
            if (ImeGuard.ownsKey(inputMethodComposing, event.key)) event.accepted = true
        }
    }
    }

    Timer {
        id: selectionDelayTimer
        interval: (AndroidUtils.isAndroid() && root.editor) ? root.editor.blockSelectDelayMs : 0
        repeat: false
        onTriggered: {
            if (!selectionDrag.active || !root.editor) return
            selectionDrag.selectionArmed = true
            const p = root.mapToItem(root.editor, selectionDrag.centroid.pressPosition.x, selectionDrag.centroid.pressPosition.y)
            root.editor.startCrossBlockSelection(p)
        }
    }

    DragHandler {
        id: selectionDrag
        target: null
        acceptedButtons: Qt.LeftButton
        grabPermissions: (AndroidUtils.isAndroid() && root.editor && root.editor.blockSelectDelayMs > 0)
            ? PointerHandler.ApprovesTakeOverByAnything
            : PointerHandler.CanTakeOverFromAnything

        property bool selectionArmed: false

        onActiveChanged: {
            if (!root.editor) return
            if (active) {
                selectionArmed = !(AndroidUtils.isAndroid() && root.editor.blockSelectDelayMs > 0)
                if (selectionArmed) {
                    const p = root.mapToItem(root.editor, centroid.pressPosition.x, centroid.pressPosition.y)
                    root.editor.startCrossBlockSelection(p)
                } else {
                    selectionDelayTimer.restart()
                }
            } else {
                selectionDelayTimer.stop()
                if (selectionArmed) {
                    root.editor.endCrossBlockSelection()
                }
                selectionArmed = false
            }
        }

        onTranslationChanged: {
            if (!active || !root.editor || !selectionArmed) return
            const p = root.mapToItem(root.editor, centroid.position.x, centroid.position.y)
            root.editor.updateCrossBlockSelection(p)
        }
    }

    property alias textControl: textEdit
}
