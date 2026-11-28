import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "blocks"
import "TextPosition.js" as TextPosition

Item {
    id: root
    objectName: "blockDelegate_" + blockIndex

    property int blockIndex: 0
    property string blockType: "paragraph"
    property string content: ""
    property int depth: 0
    property bool checked: false
    property bool collapsed: false
    property string language: ""
    property string blockId: ""
    // A code block whose language is a registered REPL provider's fence (SchemeReplController
    // providers: "zinc-repl", "zinc-repl-gambit", ...) is a REPL cell where some provider can
    // run; elsewhere (mobile, builds without a helper) it shows as an ordinary code block with
    // its source. A cell stays a cell when only another provider's helper exists, so Run can
    // say what is missing.
    // Reads `providers` (not the invokable lookups) so the binding follows providersChanged: a
    // package that is disabled or removed turns its cells back into ordinary code blocks.
    readonly property var _replProviders: !!editor && !!editor.replController ? editor.replController.providers : []
    readonly property bool isReplCell: blockType === "code" &&
                                       _replProviders.some(p => p.fence === language) &&
                                       _replProviders.some(p => p.available)
    property int headingLevel: 1
    property bool debugKanban: false
    property var editor: null
    property var textControl: (blockLoader.item && blockLoader.item.textControl) ? blockLoader.item.textControl : null
    property var todoCheckboxControl: (blockLoader.item && ("checkboxControl" in blockLoader.item)) ? blockLoader.item.checkboxControl : null
    property var remoteCursorTextControl: (blockLoader.item && ("remoteCursorTextControl" in blockLoader.item)) ? blockLoader.item.remoteCursorTextControl : textControl
    // The text item currently on screen: the rendered view of an unfocused text block, else textControl.
    readonly property var displayedTextControl: remoteCursorTextControl || textControl
    property var blockControl: blockLoader.item

    // Text blocks build their editable control lazily; this creates it when the editor needs it
    // (focus, cross-block selection, caret mapping). Other blocks just return textControl.
    function ensureTextControl() {
        const block = blockLoader.item
        if (block && ("ensureTextControl" in block)) return block.ensureTextControl()
        return root.textControl
    }
    property var inlineRuns: (blockLoader.item && ("inlineRuns" in blockLoader.item)) ? blockLoader.item.inlineRuns : []
    property var typingAttrs: (blockLoader.item && ("typingAttrs" in blockLoader.item)) ? blockLoader.item.typingAttrs : ({})
    readonly property bool rangeSelected: editor &&
        editor.selectionStartBlockIndex >= 0 &&
        blockIndex >= editor.selectionStartBlockIndex &&
        blockIndex <= editor.selectionEndBlockIndex
    readonly property bool searchHighlighted: editor && editor.searchHighlightBlockIndex === blockIndex
    // Touch platforms keep the gutters free for scrolling: no range-select gutter, and reordering needs a press-and-hold.
    property bool touchPlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"

    signal contentEdited(string newContent)
    signal blockEnterPressed()
    signal blockBackspaceOnEmpty()
    signal requestIndent()
    signal requestOutdent()
    signal requestMoveUp()
    signal requestMoveDown()
    signal blockCheckedToggled()
    signal blockCollapseToggled()
    signal languageEdited(string newLanguage)
    signal blockFocused()
    signal linkClicked(string pageId)
    signal cursorMoved(int cursorPos)

    implicitHeight: blockLoader.height

    Binding {
        target: root.textControl
        property: "selectionColor"
        value: "transparent"
        when: root.rangeSelected && root.editor.hasCrossBlockSelection &&
              root.textControl !== null
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: root.textControl
        property: "selectedTextColor"
        value: root.textControl ? root.textControl.color : ThemeManager.text
        when: root.rangeSelected && root.editor.hasCrossBlockSelection &&
              root.textControl !== null
        restoreMode: Binding.RestoreBindingOrValue
    }

    Rectangle {
        anchors.fill: parent
        color: root.rangeSelected ? ThemeManager.accentLight : (root.searchHighlighted ? ThemeManager.accentLight : "transparent")
        border.width: root.searchHighlighted ? 1 : 0
        border.color: ThemeManager.accent
        radius: ThemeManager.radiusSmall
    }

    property var activeRemoteCursors: []

    Timer {
        id: remoteCursorRefreshTimer
        interval: 0
        repeat: false
        onTriggered: root.refreshRemoteCursorIndicator()
    }

    function scheduleRemoteCursorRefresh() {
        remoteCursorRefreshTimer.restart()
    }

    Item {
        id: remoteCursorLayer
        anchors.fill: parent

        Repeater {
            id: remoteCursorRepeater
            model: root.activeRemoteCursors

            delegate: Rectangle {
                color: ThemeManager.remoteCursor
                width: 2
                x: modelData.x
                y: modelData.y
                height: modelData.height
                visible: modelData.height > 0
            }
        }
    }

    function refreshRemoteCursorIndicator() {
        const cursorControl = root.remoteCursorTextControl
        if (!root.editor || !cursorControl) {
            root.activeRemoteCursors = []
            return
        }
        if (!("showRemoteCursor" in root.editor) || !root.editor.showRemoteCursor) {
            root.activeRemoteCursors = []
            return
        }
        if (!("pageId" in root.editor)) {
            root.activeRemoteCursors = []
            return
        }

        const entries = []

        const addEntry = function(cursorPos, slotIndex) {
            if (cursorPos < 0) return
            const rect = TextPosition.rectangleAt(cursorControl, cursorPos)
            const p = cursorControl.mapToItem(root, rect.x, rect.y)
            const controlOrigin = cursorControl.mapToItem(root, 0, 0)
            const h = rect.height > 0 ? rect.height : cursorControl.cursorRectangle.height
            entries.push({
                x: Math.max(p.x, controlOrigin.x) + (slotIndex * 3),
                y: p.y,
                height: h
            })
        }

        const hasMulti =
            ("remoteCursors" in root.editor) &&
            root.editor.remoteCursors &&
            root.editor.remoteCursors.length > 0
        if (hasMulti) {
            let slot = 0
            for (let i = 0; i < root.editor.remoteCursors.length; i++) {
                const c = root.editor.remoteCursors[i] || {}
                if ((c.pageId || "") !== (root.editor.pageId || "")) continue
                if ((c.blockIndex === undefined ? -1 : c.blockIndex) !== root.blockIndex) continue
                addEntry(c.cursorPos === undefined ? -1 : c.cursorPos, slot)
                slot++
            }
            root.activeRemoteCursors = entries
            return
        }

        if (!("remoteCursorPageId" in root.editor) || !("remoteCursorBlockIndex" in root.editor) || !("remoteCursorPos" in root.editor)) {
            root.activeRemoteCursors = []
            return
        }
        if (root.editor.remoteCursorPageId !== root.editor.pageId ||
            root.editor.remoteCursorBlockIndex !== root.blockIndex) {
            root.activeRemoteCursors = []
            return
        }
        addEntry(root.editor.remoteCursorPos, 0)
        root.activeRemoteCursors = entries
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // Indent spacing
        Item {
            id: indentSpacer
            width: depth * ThemeManager.blockIndent
        }

        // Block content
        Loader {
            id: blockLoader

            Layout.fillWidth: true

            onLoaded: root.scheduleRemoteCursorRefresh()

            sourceComponent: {
                switch (blockType) {
                    case "heading": return headingComponent
                    case "todo": return todoComponent
                    case "image": return imageComponent
                    case "columns": return columnsComponent
                    case "table": return tableComponent
                    case "kanban": return kanbanComponent
                    case "recurring": return recurringComponent
                    case "calendar": return calendarComponent
                    case "chat": return chatComponent
                    case "code": return root.isReplCell ? replComponent : codeComponent
                    case "quote": return quoteComponent
                    case "divider": return dividerComponent
                    case "toggle": return toggleComponent
                    default: return paragraphComponent
                }
            }
        }
    }

    Text {
        id: lineNumberLabel
        objectName: "blockLineNumber"
        visible: EditorPreferences.showLineNumbers && root.editor !== null
        text: root.editor ? (root.editor.blockLineNumbers[root.blockIndex] || "") : ""
        // Share the first text line's baseline; geometry reads below are binding dependencies for mapToItem.
        y: {
            const control = root.displayedTextControl
            if (!visible || !control) return ThemeManager.spacingSmall
            void (root.height + blockLoader.y + control.y + control.height + control.baselineOffset)
            return control.mapToItem(root, 0, control.baselineOffset).y - baselineOffset
        }
        anchors.right: gutterLayer.left
        anchors.rightMargin: ThemeManager.spacingSmall
        color: ThemeManager.textMuted
        font.family: ThemeManager.monoFontFamily
        font.pixelSize: ThemeManager.fontSizeSmall
    }

    // Selection + drag gutter (position-adjustable; placed outside layout so it doesn't shift content).
    Item {
        id: gutterLayer
        width: 38
        height: parent.height
        x: indentSpacer.width + ThemeManager.spacingSmall + EditorPreferences.gutterPositionPx - width

        MouseArea {
            anchors.fill: parent
            z: 2
            objectName: "tableMarginContextArea"
            enabled: root.blockType === "table" && !root.touchPlatform
            acceptedButtons: Qt.RightButton
            onClicked: function(mouse) {
                if (!blockLoader.item) return
                const point = mapToItem(blockLoader.item, mouse.x, mouse.y)
                blockLoader.item.openDesignatorsMenu(point.x, point.y)
            }
        }

        // Selection gutter (drag to select a range of blocks)
        Item {
            width: 14
            height: parent.height

            MouseArea {
                id: selectionGutter
                anchors.fill: parent
                enabled: !root.touchPlatform
                hoverEnabled: true
                cursorShape: Qt.IBeamCursor
                preventStealing: true

                onPressed: function(mouse) {
                    if (!root.editor) return
                    if (mouse.modifiers & Qt.ShiftModifier) {
                        root.editor.extendBlockRangeSelectionToIndex(root.blockIndex)
                    } else {
                        root.editor.startBlockRangeSelection(root.blockIndex)
                        const p = selectionGutter.mapToItem(root.editor, mouse.x, mouse.y)
                        root.editor.updateBlockRangeSelectionByEditorY(p.y)
                    }
                    mouse.accepted = true
                }

                onPositionChanged: function(mouse) {
                    if (!pressed || !root.editor) return
                    const p = selectionGutter.mapToItem(root.editor, mouse.x, mouse.y)
                    root.editor.updateBlockRangeSelectionByEditorY(p.y)
                    mouse.accepted = true
                }

                onReleased: {
                    if (root.editor) root.editor.endBlockRangeSelection()
                }
            }
        }

        // Drag handle (appears on hover)
        Item {
            x: 14
            width: 24
            height: parent.height

            Rectangle {
                id: dragHandleVisual
                objectName: "blockDragHandleVisual"
                anchors.centerIn: parent
                width: 18
                height: 18
                radius: ThemeManager.radiusSmall
                color: dragHandle.containsMouse ? ThemeManager.surfaceHover : "transparent"
                visible: blockHover.hovered || dragHandle.containsMouse || dragHandle.reordering

                Text {
                    anchors.centerIn: parent
                    text: "⋮⋮"
                    color: ThemeManager.textMuted
                    font.pixelSize: 10
                }
            }

            // Kept outside the visual so a touch that starts here survives the hover-driven visibility change.
            MouseArea {
                id: dragHandle
                objectName: "blockDragHandle"
                anchors.fill: dragHandleVisual
                hoverEnabled: true
                cursorShape: Qt.SizeAllCursor
                preventStealing: reordering
                pressAndHoldInterval: 400

                property bool reordering: false

                function startReorder(mouse) {
                    if (!root.editor) return
                    reordering = true
                    root.editor.startReorderBlock(root.blockIndex)
                    var p = dragHandle.mapToItem(root.editor, mouse.x, mouse.y)
                    root.editor.updateReorderBlockByEditorY(p.y)
                }

                function endReorder() {
                    if (!reordering) return
                    reordering = false
                    if (root.editor) root.editor.endReorderBlock()
                }

                onPressed: function(mouse) {
                    if (!root.touchPlatform) startReorder(mouse)
                }

                onPressAndHold: function(mouse) {
                    if (root.touchPlatform && !reordering) startReorder(mouse)
                }

                onPositionChanged: function(mouse) {
                    if (!pressed || !reordering || !root.editor) return
                    var p = dragHandle.mapToItem(root.editor, mouse.x, mouse.y)
                    root.editor.updateReorderBlockByEditorY(p.y)
                }

                onReleased: endReorder()
                onCanceled: endReorder()
            }
        }
    }

    // Passive, so hover still reaches the block content (link cursors and tooltips).
    HoverHandler {
        id: blockHover
    }

    MouseArea {
        id: multiSelectContextMenuMouse
        cursorShape: undefined
        anchors.fill: parent
        enabled: !root.touchPlatform
        acceptedButtons: Qt.RightButton
        z: 10

        onPressed: function(mouse) {
            if (!root.editor || !root.rangeSelected || !root.editor.hasCrossBlockSelection) {
                mouse.accepted = false
                return
            }
            const p = multiSelectContextMenuMouse.mapToItem(root.editor, mouse.x, mouse.y)
            if (root.editor.openCrossBlockContextMenuAt) {
                root.editor.openCrossBlockContextMenuAt(p.x, p.y)
                mouse.accepted = true
                return
            }
            mouse.accepted = false
        }
    }

    Connections {
        target: root.textControl
        enabled: root.textControl !== null

        function onCursorPositionChanged() {
            if (!root.textControl) return
            if (root.textControl.activeFocus) {
                root.cursorMoved(root.textControl.cursorPosition)
            }
        }

        function onActiveFocusChanged() {
            if (!root.textControl) return
            if (root.textControl.activeFocus) {
                root.cursorMoved(root.textControl.cursorPosition)
            }
        }

        function onTextChanged() {
            root.refreshRemoteCursorIndicator()
        }

        function onXChanged() { root.scheduleRemoteCursorRefresh() }
        function onYChanged() { root.scheduleRemoteCursorRefresh() }
        function onWidthChanged() { root.scheduleRemoteCursorRefresh() }
        function onHeightChanged() { root.scheduleRemoteCursorRefresh() }
    }

    Connections {
        target: root.remoteCursorTextControl
        enabled: root.remoteCursorTextControl !== null && root.remoteCursorTextControl !== root.textControl

        function onTextChanged() { root.scheduleRemoteCursorRefresh() }
        function onXChanged() { root.scheduleRemoteCursorRefresh() }
        function onYChanged() { root.scheduleRemoteCursorRefresh() }
        function onWidthChanged() { root.scheduleRemoteCursorRefresh() }
        function onHeightChanged() { root.scheduleRemoteCursorRefresh() }
    }

    Connections {
        target: root.editor
        enabled: root.editor !== null
        ignoreUnknownSignals: true

        function onShowRemoteCursorChanged() { root.refreshRemoteCursorIndicator() }
        function onRemoteCursorsChanged() { root.refreshRemoteCursorIndicator() }
        function onRemoteCursorPageIdChanged() { root.refreshRemoteCursorIndicator() }
        function onRemoteCursorBlockIndexChanged() { root.refreshRemoteCursorIndicator() }
        function onRemoteCursorPosChanged() { root.refreshRemoteCursorIndicator() }
        function onPageIdChanged() { root.refreshRemoteCursorIndicator() }
    }

    Component.onCompleted: {
        root.scheduleRemoteCursorRefresh()
    }
    onBlockIndexChanged: {
        root.scheduleRemoteCursorRefresh()
    }
    onWidthChanged: root.scheduleRemoteCursorRefresh()
    onHeightChanged: root.scheduleRemoteCursorRefresh()

    // Block type components
    Component {
        id: paragraphComponent
        ParagraphBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onIndentRequested: root.requestIndent()
            onOutdentRequested: root.requestOutdent()
            onMoveUpRequested: root.requestMoveUp()
            onMoveDownRequested: root.requestMoveDown()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: headingComponent
        HeadingBlock {
            level: root.headingLevel
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: todoComponent
        TodoBlock {
            content: root.content
            isChecked: root.checked
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onCheckedToggled: root.blockCheckedToggled()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: imageComponent
        ImageBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: columnsComponent
        ColumnsBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: tableComponent
        TableBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: kanbanComponent
        KanbanBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            debugKanban: root.debugKanban
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: recurringComponent
        RecurringListBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: calendarComponent
        CalendarBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: chatComponent
        ChatBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: codeComponent
        CodeBlock {
            blockSelected: root.rangeSelected
            content: root.content
            codeLanguage: root.language
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onLanguageEdited: (newLanguage) => root.languageEdited(newLanguage)
            onEnterPressed: root.blockEnterPressed()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: replComponent
        ReplBlock {
            blockSelected: root.rangeSelected
            content: root.content
            codeLanguage: root.language
            cellId: root.blockId
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onLanguageEdited: (newLanguage) => root.languageEdited(newLanguage)
            onEnterPressed: root.blockEnterPressed()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: quoteComponent
        QuoteBlock {
            content: root.content
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onBackspaceOnEmpty: root.blockBackspaceOnEmpty()
            onBlockFocused: root.blockFocused()
        }
    }

    Component {
        id: dividerComponent
        DividerBlock { editor: root.editor }
    }

    Component {
        id: toggleComponent
        ToggleBlock {
            content: root.content
            isCollapsed: root.collapsed
            editor: root.editor
            blockIndex: root.blockIndex
            multiBlockSelectionActive: root.editor ? root.editor.hasCrossBlockSelection : false
            onContentEdited: (newContent) => root.contentEdited(newContent)
            onEnterPressed: root.blockEnterPressed()
            onCollapseToggled: root.blockCollapseToggled()
            onBlockFocused: root.blockFocused()
        }
    }
    
}
