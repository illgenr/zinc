import QtQuick
import zinc
import "BlockRenderStyle.js" as BlockRenderStyle
import "ImeGuard.js" as ImeGuard

Item {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1

    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal blockFocused()

    readonly property color defaultBackgroundColor: "transparent"
    readonly property int minimumColumnWidth: 180
    readonly property int responsiveColumnCount: Math.max(
        1,
        Math.min(colTexts.length,
                 Math.floor((width + columnsFlow.spacing) /
                            (minimumColumnWidth + columnsFlow.spacing))))

    property bool updatingFromModel: false
    property var colTexts: []
    property string lastEmittedContent: ""
    property int activeColumnIndex: -1
    property var activeCellItem: null
    property var textControl: activeCellItem ? activeCellItem.editorControl : keyCatcher
    property var inlineRuns: activeCellItem ? activeCellItem.inlineRuns : []
    property var typingAttrs: activeCellItem ? activeCellItem.typingAttrs : ({})

    property int pendingSlashColumn: -1
    property int pendingSlashStart: -1
    property int pendingSlashEnd: -1

    function normalizeCols(cols) {
        if (!cols || cols.length < 1) return ["", ""]
        return cols.map(value => (value === null || value === undefined) ? "" : String(value))
    }

    function loadFromContent() {
        if (root.content === root.lastEmittedContent) return
        updatingFromModel = true
        try {
            const obj = JSON.parse(root.content || "")
            colTexts = normalizeCols(obj && obj.cols ? obj.cols : null)
        } catch (error) {
            colTexts = ["", ""]
        }
        updatingFromModel = false
    }

    function emitContent() {
        if (updatingFromModel) return
        const json = JSON.stringify({ cols: colTexts })
        if (json === root.content || json === root.lastEmittedContent) return
        root.lastEmittedContent = json
        root.contentEdited(json)
    }

    function updateColumn(columnIndex, markup) {
        if (columnIndex < 0 || columnIndex >= colTexts.length) return false
        const next = colTexts.slice()
        const value = markup || ""
        if (next[columnIndex] === value) return false
        next[columnIndex] = value
        colTexts = next
        emitContent()
        return true
    }

    function slashTokenAt(text, cursorPosition) {
        const value = text || ""
        const position = Math.max(0, Math.min(cursorPosition, value.length))
        const prefix = value.substring(0, position)
        const boundary = Math.max(prefix.lastIndexOf(" "),
                                  prefix.lastIndexOf("\n"),
                                  prefix.lastIndexOf("\t"))
        const start = boundary + 1
        if (start < 0 || start >= prefix.length || prefix[start] !== "/") return null
        return { start: start, end: position, filter: prefix.substring(start + 1) }
    }

    function currentLineRange(text, position) {
        const value = text || ""
        const cursor = Math.max(0, Math.min(position, value.length))
        const previousNewline = value.lastIndexOf("\n", Math.max(0, cursor - 1))
        const nextNewline = value.indexOf("\n", cursor)
        return {
            start: previousNewline < 0 ? 0 : previousNewline + 1,
            end: nextNewline < 0 ? value.length : nextNewline
        }
    }

    function contentWithoutLeadingMarker(text) {
        return (text || "").replace(/^\s*(?:#{1,3}\s+|[-*•]\s+|\d+[.)]\s+|-\s+\[[ xX]\]\s+)/, "")
    }

    function blockPrefixForCommand(command) {
        if (!command) return null
        if (command.type === "heading") return "#".repeat(Math.max(1, Math.min(3, command.level || 1))) + " "
        if (command.type === "bulleted") return "- "
        if (command.type === "numbered") return "1. "
        if (command.type === "todo") return "- [ ] "
        if (command.type === "paragraph") return ""
        return null
    }

    function inlineFormatForCommand(command) {
        if (!command) return null
        if (command.type === "bold") return { type: "bold", toggle: true }
        if (command.type === "italic") return { type: "italic", toggle: true }
        if (command.type === "underline") return { type: "underline", toggle: true }
        if (command.type === "strike") return { type: "strike", toggle: true }
        return null
    }

    function applySlashCommandToColumn(columnIndex, command, tokenStart, tokenEnd) {
        if (columnIndex < 0 || columnIndex >= colTexts.length || !command) return false
        const cell = columnsRepeater.itemAt(columnIndex)
        const parsed = InlineRichText.parse(colTexts[columnIndex] || "", DataStore.pageTitles)
        const plainText = cell ? (cell.editorControl.text || "") : (parsed.text || "")
        const runs = cell ? (cell.inlineRuns || []) : (parsed.runs || [])
        const typing = cell ? (cell.typingAttrs || ({})) : ({})
        const start = Math.max(0, Math.min(tokenStart, tokenEnd, plainText.length))
        const end = Math.max(start, Math.min(Math.max(tokenStart, tokenEnd), plainText.length))
        const withoutToken = plainText.substring(0, start) + plainText.substring(end)
        const reconciled = InlineRichText.reconcileTextChange(plainText,
                                                              withoutToken,
                                                              runs,
                                                              typing,
                                                              start)
        let nextRuns = reconciled && ("runs" in reconciled) ? (reconciled.runs || []) : runs
        let nextTyping = reconciled && ("typingAttrs" in reconciled) ? (reconciled.typingAttrs || ({})) : typing
        let result = null

        const prefix = blockPrefixForCommand(command)
        if (prefix !== null) {
            const line = currentLineRange(withoutToken, start)
            const markerless = contentWithoutLeadingMarker(withoutToken.substring(line.start, line.end)).trim()
            const replacement = prefix + markerless
            const nextText = withoutToken.substring(0, line.start) + replacement + withoutToken.substring(line.end)
            const blockReconciled = InlineRichText.reconcileTextChange(withoutToken,
                                                                       nextText,
                                                                       nextRuns,
                                                                       nextTyping,
                                                                       line.start + replacement.length)
            result = {
                text: nextText,
                runs: blockReconciled && ("runs" in blockReconciled) ? (blockReconciled.runs || []) : nextRuns,
                typingAttrs: blockReconciled && ("typingAttrs" in blockReconciled) ? (blockReconciled.typingAttrs || ({})) : nextTyping,
                cursorPosition: line.start + replacement.length
            }
        } else {
            const format = inlineFormatForCommand(command)
            if (format === null) return false
            const line = currentLineRange(withoutToken, start)
            const beforeToken = withoutToken.substring(line.start, start).replace(/\s+$/, "")
            const selectionEnd = line.start + beforeToken.length
            result = InlineRichText.applyFormat(withoutToken,
                                                nextRuns,
                                                line.start,
                                                selectionEnd,
                                                selectionEnd,
                                                format,
                                                nextTyping)
        }

        if (!result) return false
        if (cell) {
            cell.applyExternalState(result)
        } else {
            updateColumn(columnIndex, InlineRichText.serialize(result.text || "", result.runs || []))
        }
        return true
    }

    function applyInlineFormatState(result) {
        if (!activeCellItem || !result) return false
        activeCellItem.applyExternalState(result)
        return true
    }

    function focusColumn(columnIndex) {
        if (columnIndex < 0 || columnIndex >= columnsRepeater.count) return false
        const cell = columnsRepeater.itemAt(columnIndex)
        if (!cell) return false
        cell.editorControl.forceActiveFocus()
        return true
    }

    function focusEntry(atEnd) {
        return focusColumn(atEnd ? columnsRepeater.count - 1 : 0)
    }

    function updateSlashMenu(columnIndex, control) {
        const token = slashTokenAt(control.text || "", control.cursorPosition)
        if (token === null) {
            if (pendingSlashColumn === columnIndex) closeSlashMenu()
            return
        }

        pendingSlashColumn = columnIndex
        pendingSlashStart = token.start
        pendingSlashEnd = token.end
        columnSlashMenu.filterText = token.filter || ""
        const rect = control.cursorRectangle
        const point = control.mapToItem(root, rect.x, rect.y + rect.height)
        columnSlashMenu.desiredX = point.x
        columnSlashMenu.desiredY = point.y + ThemeManager.spacingSmall
        columnSlashMenu.open()
    }

    function closeSlashMenu() {
        columnSlashMenu.close()
        pendingSlashColumn = -1
        pendingSlashStart = -1
        pendingSlashEnd = -1
    }

    Component.onCompleted: loadFromContent()
    onContentChanged: loadFromContent()

    implicitHeight: Math.max(columnsFlow.childrenRect.height, 32)

    Flow {
        id: columnsFlow
        width: parent.width
        height: childrenRect.height
        spacing: ThemeManager.spacingMedium

        Repeater {
            id: columnsRepeater
            model: root.colTexts.length

            delegate: Rectangle {
                id: cellFrame
                objectName: "columnCell_" + index

                property alias editorControl: colEdit
                property var inlineRuns: []
                property var typingAttrs: ({})
                property string lastMarkup: ""
                property string lastPlainText: ""
                property bool syncing: false
                readonly property bool showRendered: !colEdit.activeFocus
                readonly property string markup: root.colTexts[index] || ""

                width: (columnsFlow.width - columnsFlow.spacing * (root.responsiveColumnCount - 1)) /
                       root.responsiveColumnCount
                implicitHeight: Math.max((showRendered ? rendered.implicitHeight : colEdit.contentHeight) +
                                         ThemeManager.spacingSmall * 2,
                                         32)
                height: implicitHeight
                radius: ThemeManager.radiusSmall
                color: root.defaultBackgroundColor
                border.width: colEdit.activeFocus ? 1 : 0
                border.color: ThemeManager.accent

                function renderHtml() {
                    const markdown = markup.replace(/\[([ xX])\]/g,
                                                    (match, value) => (value === "x" || value === "X") ? "☑" : "☐")
                    if (BlockRenderStyle.isListText(markdown)) {
                        return BlockRenderStyle.plainListText(markdown,
                                                              ThemeManager.fontFamily,
                                                              ThemeManager.fontSizeNormal,
                                                              "")
                    }
                    return BlockRenderStyle.bodyText(Cmark.toHtml(markdown, DataStore.pageTitles),
                                                     ThemeManager.fontFamily,
                                                     ThemeManager.fontSizeNormal,
                                                     "")
                }

                function syncFromMarkup() {
                    if (syncing || markup === lastMarkup) return
                    syncing = true
                    const parsed = InlineRichText.parse(markup, DataStore.pageTitles)
                    inlineRuns = parsed && ("runs" in parsed) ? (parsed.runs || []) : []
                    const cursorPos = colEdit.cursorPosition
                    const wasAtEnd = cursorPos === colEdit.text.length
                    const plain = parsed && ("text" in parsed) ? (parsed.text || "") : ""
                    const textChanged = colEdit.text !== plain
                    lastPlainText = plain
                    lastMarkup = markup
                    if (colEdit.text !== lastPlainText) colEdit.text = lastPlainText
                    if (textChanged) colEdit.cursorPosition = wasAtEnd ? plain.length : Math.min(cursorPos, plain.length)
                    syncing = false
                }

                Connections {
                    target: DataStore
                    function onPageTitlesChanged() {
                        lastMarkup = ""
                        syncFromMarkup()
                    }
                }

                function applyExternalState(result) {
                    if (!result || !("text" in result)) return false
                    const nextText = result.text || ""
                    const nextRuns = result.runs || []
                    syncing = true
                    colEdit.text = nextText
                    inlineRuns = nextRuns
                    typingAttrs = ("typingAttrs" in result) ? (result.typingAttrs || ({})) : typingAttrs
                    lastPlainText = nextText
                    const nextMarkup = InlineRichText.serialize(nextText, nextRuns)
                    lastMarkup = nextMarkup
                    syncing = false
                    root.updateColumn(index, nextMarkup)
                    Qt.callLater(() => {
                        colEdit.forceActiveFocus()
                        if ("cursorPosition" in result) colEdit.cursorPosition = result.cursorPosition
                        if (("selectionStart" in result) && ("selectionEnd" in result)) {
                            colEdit.select(result.selectionStart, result.selectionEnd)
                        }
                    })
                    return true
                }

                onMarkupChanged: syncFromMarkup()
                Component.onCompleted: syncFromMarkup()

                TextEdit {
                    id: rendered
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    textFormat: Text.RichText
                    text: cellFrame.renderHtml()
                    color: ThemeManager.text
                    font.family: ThemeManager.fontFamily
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: TextEdit.Wrap
                    readOnly: true
                    selectByMouse: false
                    visible: cellFrame.showRendered

                    SpellCheckHighlighter {
                        document: rendered.textDocument
                        spellCheckEnabled: GeneralPreferences.spellCheckEnabled && Qt.platform.os !== "android" && Qt.platform.os !== "ios"
                        spellingColor: ThemeManager.danger
                    }

                    TapHandler {
                        acceptedButtons: Qt.LeftButton
                        onTapped: colEdit.forceActiveFocus()
                    }
                }

                TextEdit {
                    id: colEdit
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    persistentSelection: true
                    color: ThemeManager.text
                    font.family: ThemeManager.fontFamily
                    font.pixelSize: ThemeManager.fontSizeNormal
                    visible: !cellFrame.showRendered
                    Keys.priority: Keys.BeforeItem

                    SpellCheckHighlighter {
                        spellCheckEnabled: GeneralPreferences.spellCheckEnabled && Qt.platform.os !== "android" && Qt.platform.os !== "ios"
                        spellingColor: ThemeManager.danger
                        document: colEdit.textDocument
                        runs: cellFrame.inlineRuns
                    }

                    onTextChanged: {
                        if (cellFrame.syncing) return
                        const before = cellFrame.lastPlainText
                        const after = text
                        if (before !== after) {
                            const reconciled = InlineRichText.reconcileTextChange(before,
                                                                                 after,
                                                                                 cellFrame.inlineRuns || [],
                                                                                 cellFrame.typingAttrs || ({}),
                                                                                 cursorPosition)
                            cellFrame.inlineRuns = reconciled && ("runs" in reconciled) ? (reconciled.runs || []) : cellFrame.inlineRuns
                            cellFrame.typingAttrs = reconciled && ("typingAttrs" in reconciled) ? (reconciled.typingAttrs || ({})) : cellFrame.typingAttrs
                            cellFrame.lastPlainText = after
                            const nextMarkup = InlineRichText.serialize(after, cellFrame.inlineRuns || [])
                            cellFrame.lastMarkup = nextMarkup
                            root.updateColumn(index, nextMarkup)
                        }
                        root.updateSlashMenu(index, colEdit)
                    }

                    onCursorPositionChanged: {
                        if (cellFrame.syncing) return
                        cellFrame.typingAttrs = InlineRichText.attrsAt(cellFrame.inlineRuns || [], cursorPosition)
                    }

                    onActiveFocusChanged: {
                        if (!activeFocus) return
                        root.activeColumnIndex = index
                        root.activeCellItem = cellFrame
                        root.blockFocused()
                    }

                    Keys.onReturnPressed: function(event) {
                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                            event.accepted = true
                            return
                        }
                        if (event.modifiers & Qt.ControlModifier) {
                            event.accepted = true
                            root.enterPressed()
                        } else {
                            event.accepted = false
                        }
                    }

                    Keys.onPressed: function(event) {
                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                            event.accepted = true
                            return
                        }
                        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                            const reverse = event.key === Qt.Key_Backtab || (event.modifiers & Qt.ShiftModifier)
                            const next = index + (reverse ? -1 : 1)
                            if (next >= 0 && next < columnsRepeater.count) {
                                event.accepted = true
                                root.focusColumn(next)
                            }
                            return
                        }
                        if (root.editor && root.editor.handleEditorKeyEvent && root.editor.handleEditorKeyEvent(event)) return
                        if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_V && root.editor) {
                            if (root.editor.pasteFromClipboard(root.blockIndex)) event.accepted = true
                        } else if (event.key === Qt.Key_Backspace && text.length === 0 &&
                                   root.colTexts.every(value => (value || "").length === 0)) {
                            event.accepted = true
                            root.backspaceOnEmpty()
                        }
                    }
                }
            }
        }
    }

    SlashMenu {
        id: columnSlashMenu
        objectName: "columnSlashMenu"
        parent: root
        z: 1000
        commands: [
            // Shares SlashMenu's translation context; SlashMenu translates labels where it shows them (L1.4).
            { type: "paragraph", label: QT_TRANSLATE_NOOP("SlashMenu", "Text"), description: QT_TRANSLATE_NOOP("SlashMenu", "Plain text"), icon: "T" },
            { type: "heading", level: 1, label: QT_TRANSLATE_NOOP("SlashMenu", "Heading 1"), description: QT_TRANSLATE_NOOP("SlashMenu", "Large heading"), icon: "H1" },
            { type: "heading", level: 2, label: QT_TRANSLATE_NOOP("SlashMenu", "Heading 2"), description: QT_TRANSLATE_NOOP("SlashMenu", "Medium heading"), icon: "H2" },
            { type: "heading", level: 3, label: QT_TRANSLATE_NOOP("SlashMenu", "Heading 3"), description: QT_TRANSLATE_NOOP("SlashMenu", "Small heading"), icon: "H3" },
            { type: "bold", label: QT_TRANSLATE_NOOP("SlashMenu", "Bold"), description: QT_TRANSLATE_NOOP("SlashMenu", "Bold current text"), icon: "B" },
            { type: "italic", label: QT_TRANSLATE_NOOP("SlashMenu", "Italic"), description: QT_TRANSLATE_NOOP("SlashMenu", "Italicize current text"), icon: "I" },
            { type: "underline", label: QT_TRANSLATE_NOOP("SlashMenu", "Underline"), description: QT_TRANSLATE_NOOP("SlashMenu", "Underline current text"), icon: "U" },
            { type: "strike", label: QT_TRANSLATE_NOOP("SlashMenu", "Strikethrough"), description: QT_TRANSLATE_NOOP("SlashMenu", "Strike current text"), icon: "S" },
            { type: "bulleted", label: QT_TRANSLATE_NOOP("SlashMenu", "Bulleted list"), description: QT_TRANSLATE_NOOP("SlashMenu", "Start a bulleted list"), icon: "•" },
            { type: "numbered", label: QT_TRANSLATE_NOOP("SlashMenu", "Numbered list"), description: QT_TRANSLATE_NOOP("SlashMenu", "Start a numbered list"), icon: "1." },
            { type: "todo", label: QT_TRANSLATE_NOOP("SlashMenu", "To-do"), description: QT_TRANSLATE_NOOP("SlashMenu", "Start a task list"), icon: "☐" }
        ]

        onCommandSelected: function(command) {
            const column = root.pendingSlashColumn
            if (root.applySlashCommandToColumn(column,
                                               command,
                                               root.pendingSlashStart,
                                               root.pendingSlashEnd)) {
                root.closeSlashMenu()
                Qt.callLater(() => root.focusColumn(column))
            }
        }
    }

    TextEdit {
        id: keyCatcher
        visible: false
        text: ""
    }
}
