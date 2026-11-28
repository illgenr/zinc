import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "ImeGuard.js" as ImeGuard

Rectangle {
    id: root
    
    property string content: ""
    property string codeLanguage: ""
    property var editor: null
    property int blockIndex: -1
    property bool multiBlockSelectionActive: false
    property bool blockSelected: false
    property bool copyFeedbackVisible: false
    // A Scheme REPL cell's input (ReplBlock): Ctrl+Return asks to run instead of adding a line.
    property bool runnable: false
    property string placeholderText: qsTr("// Enter code here")
    // Editor assistance (CodeAssist.qml), used by REPL cells: a controller answering
    // requestCompletions / requestHover, the cell it belongs to, and the language it is written in.
    property var assistController: null
    property string assistCellId: ""
    property string assistFence: ""
    property bool assistAutomatic: true
    // Token colouring (CodeHighlighter): "scheme", "python"; empty colours nothing.
    property string highlightLanguage: ""
    readonly property alias assist: assistHelper
    readonly property bool _mobilePlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
    
    signal contentEdited(string newContent)
    signal languageEdited(string newLanguage)
    signal blockFocused()
    signal enterPressed()
    signal runRequested()
    
    implicitHeight: Math.max(codeEdit.contentHeight + 60, 80)
    
    color: root.blockSelected ? ThemeManager.accentLight : ThemeManager.codeBackground
    border.width: 1
    border.color: root.blockSelected ? ThemeManager.accent : ThemeManager.codeBorder
    radius: ThemeManager.radiusSmall

    function focusCodeStart() {
        codeEdit.forceActiveFocus()
        codeEdit.cursorPosition = 0
    }

    function focusPreviousBlock() {
        if (!root.editor) return
        if (root.blockIndex > 0) root.editor.focusBlockAt(root.blockIndex - 1, -1)
        else root.editor.focusTitleAtEnd()
    }

    function openContextMenuAt(localX, localY) {
        if (root.editor && root.editor.openTextContextMenuForBlock) {
            root.editor.openTextContextMenuForBlock(root.blockIndex, codeEdit, localX, localY)
        }
    }
    
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: ThemeManager.spacingSmall
        spacing: ThemeManager.spacingSmall
        
        // Language selector
        RowLayout {
            Layout.fillWidth: true
            
            TextField {
                id: langField
                objectName: "codeBlockLanguageField"
                
                Layout.preferredWidth: 120
                
                text: root.codeLanguage
                //: Placeholder for the programming language of a code block
                placeholderText: qsTr("language")
                color: ThemeManager.textSecondary
                font.family: ThemeManager.monoFontFamily
                font.pixelSize: ThemeManager.fontSizeSmall
                
                background: Rectangle {
                    color: "transparent"
                }

                Keys.onPressed: function(event) {
                    if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                        event.accepted = true
                        return
                    }
                    if ((event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) && root.editor) {
                        root.editor.handleEditorKeyEvent(event)
                        return
                    }
                    if (event.key === Qt.Key_Backtab ||
                        (event.key === Qt.Key_Up && event.modifiers === 0)) {
                        root.focusPreviousBlock()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Down && event.modifiers === 0) {
                        copyButton.forceActiveFocus()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Tab ||
                               ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && event.modifiers === 0)) {
                        root.focusCodeStart()
                        event.accepted = true
                    }
                }

                onActiveFocusChanged: if (activeFocus) root.blockFocused()

                onTextChanged: {
                    if (text !== root.codeLanguage) {
                        root.languageEdited(text)
                    }
                }
            }
            
            Item { Layout.fillWidth: true }

            Text {
                text: qsTr("Copied")
                visible: root.copyFeedbackVisible
                opacity: root.copyFeedbackVisible ? 1 : 0
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                font.family: ThemeManager.monoFontFamily
            }
            
            // Copy button
            ToolButton {
                id: copyButton
                objectName: "codeBlockCopyButton"
                Accessible.name: qsTr("Copy code")
                width: 24
                height: 24
                onClicked: {
                    Clipboard.setText(root.content)
                    root.copyFeedbackVisible = true
                    copiedFeedbackTimer.restart()
                }
                onActiveFocusChanged: if (activeFocus) root.blockFocused()
                Keys.onReturnPressed: function(event) {
                    event.accepted = true
                    click()
                }
                Keys.onEnterPressed: function(event) {
                    event.accepted = true
                    click()
                }
                Keys.onPressed: function(event) {
                    if (event.key === Qt.Key_Up && event.modifiers === 0) {
                        langField.forceActiveFocus()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Down && event.modifiers === 0) {
                        root.focusCodeStart()
                        event.accepted = true
                    } else if ((event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) && root.editor) {
                        root.editor.handleEditorKeyEvent(event)
                    }
                }
                onReleased: down = false
                onCanceled: down = false
                
                contentItem: Text {
                    text: "📋"
                    font.pixelSize: 12
                    color: ThemeManager.text
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                
                background: Rectangle {
                    radius: ThemeManager.radiusSmall
                    color: parent.hovered || parent.activeFocus ? ThemeManager.surfaceHover : "transparent"
                    border.width: parent.activeFocus ? 1 : 0
                    border.color: ThemeManager.accent
                }
            }
        }
        
        // Code content
        TextEdit {
            id: codeEdit

            Layout.fillWidth: true
            Layout.fillHeight: true

            text: root.content
            color: ThemeManager.text
            font.family: ThemeManager.monoFontFamily
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            persistentSelection: true
            tabStopDistance: 40
            Keys.priority: Keys.BeforeItem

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

            // Placeholder
            Text {
                text: root.placeholderText
                color: ThemeManager.textPlaceholder
                font: parent.font
                visible: parent.text.length === 0 && !parent.activeFocus
            }

            onTextChanged: {
                if (text !== root.content) {
                    root.contentEdited(text)
                }
                assistHelper.documentChanged()
            }

            onCursorPositionChanged: assistHelper.caretMoved()

            CodeHighlighter {
                objectName: "codeHighlighter"
                document: codeEdit.textDocument
                language: root.highlightLanguage
                colors: ThemeManager.codeSyntaxColors
            }

            HoverHandler {
                enabled: !root._mobilePlatform && assistHelper.active
                onPointChanged: assistHelper.pointerMoved(point.position)
                onHoveredChanged: if (!hovered) assistHelper.pointerLeft()
            }

            onActiveFocusChanged: {
                if (activeFocus) {
                    root.blockFocused()
                }
            }
            function insertAtCursor(s) {
                const pos = codeEdit.cursorPosition
                codeEdit.insert(pos, s)
                codeEdit.cursorPosition = pos + s.length
            }

            function insertNewline(event) {
                event.accepted = true
                if (root.runnable && (event.modifiers & Qt.ControlModifier)) {
                    root.runRequested()
                } else if ((event.modifiers & Qt.ShiftModifier) && root.editor &&
                    cursorPosition === text.length && selectionStart === selectionEnd) {
                    root.enterPressed()
                } else {
                    insertAtCursor("\n")
                }
            }

            function unindentLine() {
                const pos = cursorPosition
                const start = text.substring(0, pos).lastIndexOf("\n") + 1
                const indent = text.substring(start).match(/^(\t| {1,4})/)
                if (!indent) return
                remove(start, start + indent[0].length)
                cursorPosition = Math.max(start, pos - indent[0].length)
            }

            Keys.onReturnPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                // Ctrl+Return is Run, never "accept the suggestion".
                if (assistHelper.popupOpen && !(event.modifiers & Qt.ControlModifier) && assistHelper.accept()) {
                    event.accepted = true
                    return
                }
                insertNewline(event)
            }
            Keys.onEnterPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                if (assistHelper.popupOpen && !(event.modifiers & Qt.ControlModifier) && assistHelper.accept()) {
                    event.accepted = true
                    return
                }
                insertNewline(event)
            }
            Keys.onBacktabPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                event.accepted = true
                unindentLine()
            }

            Keys.onTabPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                event.accepted = true
                if (assistHelper.popupOpen && !(event.modifiers & Qt.ShiftModifier) && assistHelper.accept()) return
                if (event.modifiers & Qt.ShiftModifier) unindentLine()
                else insertAtCursor("\t")
            }

            Keys.onPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                if (assistHelper.handleKey(event)) {
                    event.accepted = true
                    return
                }
                if (event.key === Qt.Key_Up && event.modifiers === 0 &&
                    codeEdit.positionToRectangle(codeEdit.cursorPosition).y <= codeEdit.positionToRectangle(0).y) {
                    copyButton.forceActiveFocus()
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
                if (event.key === Qt.Key_Tab) {
                    event.accepted = true
                    insertAtCursor("\t")
                    return
                }
                if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_C && root.blockSelected && root.editor) {
                    event.accepted = true
                    root.editor.copyCrossBlockSelectionToClipboard()
                } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_V && root.editor) {
                    if (root.editor.pasteFromClipboard(root.blockIndex)) {
                        event.accepted = true
                    }
                } else if (event.modifiers === 0 && root.editor && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                    const nav = root.editor.adjacentBlockNavigation(root.blockIndex, event.key, codeEdit.cursorPosition, codeEdit.text.length)
                    if (nav && nav.handled) {
                        event.accepted = true
                        root.editor.focusBlockAt(nav.targetIndex, nav.targetPos)
                    }
                }
            }
        }
    }

    CodeAssist {
        id: assistHelper
        edit: codeEdit
        controller: root.assistController
        cellId: root.assistCellId
        fence: root.assistFence
        automatic: root.assistAutomatic
    }

    Timer {
        id: copiedFeedbackTimer
        interval: 1200
        repeat: false
        onTriggered: root.copyFeedbackVisible = false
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

    property alias textControl: codeEdit
}
