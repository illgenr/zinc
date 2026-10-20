import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "LinkInteraction.js" as LinkInteraction
import "ImeGuard.js" as ImeGuard

Item {
    id: root


    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    property string content: ""
    property var editor: null
    property int blockIndex: -1

    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal blockFocused()

    Shortcut {
        enabled: root.visible && root.enabled
        context: Qt.ApplicationShortcut
        sequences: ["Ctrl+Left", "Meta+Left"]
        onActivated: root.moveActiveCardByShortcut(-1)
    }
    Shortcut {
        enabled: root.visible && root.enabled
        context: Qt.ApplicationShortcut
        sequences: ["Ctrl+Right", "Meta+Right"]
        onActivated: root.moveActiveCardByShortcut(1)
    }
    Shortcut {
        enabled: root.visible && root.enabled
        context: Qt.ApplicationShortcut
        sequences: ["Ctrl+Return", "Ctrl+Enter", "Meta+Return", "Meta+Enter"]
        onActivated: root.addCardAtActiveColumn()
    }

    property bool updatingFromModel: false
    property var boardColumns: []
    property int columnCount: 0
    property bool wrapColumns: true
    readonly property bool _mobilePlatform: Qt.platform.os === "android" || Qt.platform.os === "ios"
    property string boardName: "Kanban"
    property int contextColumnIndex: -1
    property string lastSerializedContent: ""
    property bool debugKanban: Qt.application.arguments.indexOf("--debug-kanban") !== -1 ||
                               Qt.application.arguments.indexOf("-debug-kanban") !== -1
    property double lastEditMs: 0

    property int dragFromColumn: -1
    property int dragFromCard: -1
    property int dragHoverColumn: -1
    property int dragHoverCard: -1
    property bool cardDropCommitted: false
    property bool dragFromSelectedGroup: false
    property int liveDragCardColumn: -1
    property int liveDragCardIndex: -1

    property int dragFromGroup: -1
    property int dragHoverGroup: -1
    property bool groupDropCommitted: false
    property var selectedCardKeys: ({})
    property bool preserveSelectionOnNextFocus: false
    property int activeCardColumnIndex: -1
    property int activeCardIndex: -1
    property int pendingSlashCardColumn: -1
    property int pendingSlashCardIndex: -1
    property int pendingSlashReplaceStart: -1
    property int pendingSlashReplaceEnd: -1
    property bool pendingSlashDateIncludeTime: false
    property int contextCardColumnIndex: -1
    property int contextCardIndex: -1
    property var cardHeadingLevels: ({})
    property var cardTodoState: ({})
    property real columnWidthEstimate: Math.max(220,
                                                Math.min(root.width - ThemeManager.spacingLarge,
                                                         (root.width - ThemeManager.spacingSmall * 6) /
                                                         Math.max(1, Math.min(root.boardColumns.length, 3))))
    property double lastLiveReorderMs: 0

    function cloneColumns(cols) {
        return (cols || []).map(function(col) {
            return {
                title: String((col && col.title) || ""),
                cards: (col && col.cards ? col.cards : []).map(function(card) { return String(card) })
            }
        })
    }

    function cardKey(columnIndex, cardIndex) {
        return String(columnIndex) + ":" + String(cardIndex)
    }

    function focusInsideKanban() {
        const w = root.window
        if (!w || !w.activeFocusItem) return false
        let p = w.activeFocusItem
        while (p) {
            if (p === root) return true
            p = p.parent
        }
        return false
    }

    function headingLevelForCard(columnIndex, cardIndex) {
        const v = cardHeadingLevels[cardKey(columnIndex, cardIndex)]
        return (v === undefined || v === null) ? 0 : v
    }

    function setHeadingLevelForCard(columnIndex, cardIndex, level) {
        const key = cardKey(columnIndex, cardIndex)
        const next = {}
        const keys = Object.keys(cardHeadingLevels)
        for (let i = 0; i < keys.length; i++) {
            const k = keys[i]
            if (k !== key) next[k] = cardHeadingLevels[k]
        }
        if (level > 0) {
            next[key] = level
        }
        cardHeadingLevels = next
    }

    function isTodoCard(columnIndex, cardIndex, text) {
        const key = cardKey(columnIndex, cardIndex)
        if (cardTodoState[key] && cardTodoState[key].todo === true) return true
        const value = String(text || "")
        return /(^|\n)(☐ |☑ |- \[[ xX]\] )/.test(value)
    }

    function isTodoCheckedCard(columnIndex, cardIndex, text) {
        const key = cardKey(columnIndex, cardIndex)
        if (cardTodoState[key] && cardTodoState[key].todo === true) return !!cardTodoState[key].checked
        return String(text || "").startsWith("☑ ")
    }

    function setTodoCard(columnIndex, cardIndex, todo, checked) {
        const key = cardKey(columnIndex, cardIndex)
        const next = {}
        const keys = Object.keys(cardTodoState)
        for (let i = 0; i < keys.length; i++) {
            const k = keys[i]
            if (k !== key) next[k] = cardTodoState[k]
        }
        if (todo) {
            next[key] = { todo: true, checked: !!checked }
        }
        cardTodoState = next
    }

    function toggleTodoPrefix(columnIndex, cardIndex, checked) {
        const cards = (boardColumns[columnIndex] && boardColumns[columnIndex].cards) || []
        if (cardIndex < 0 || cardIndex >= cards.length) return
        const current = String(cards[cardIndex] || "")
        if (isTodoCard(columnIndex, cardIndex, current) && !current.startsWith("☐ ") && !current.startsWith("☑ ")) {
            setTodoCard(columnIndex, cardIndex, true, checked)
            return
        }
        let body = current
        if (current.startsWith("☐ ") || current.startsWith("☑ ")) {
            body = current.substring(2)
        }
        const next = (checked ? "☑ " : "☐ ") + body
        updateCardText(columnIndex, cardIndex, next)
    }

    function removeCard(columnIndex, cardIndex) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const cards = (boardColumns[columnIndex] && boardColumns[columnIndex].cards) || []
        if (cardIndex < 0 || cardIndex >= cards.length) return
        const cols = cloneColumns(boardColumns)
        cols[columnIndex].cards.splice(cardIndex, 1)
        setBoard(cols)
        if (cols[columnIndex].cards.length > 0) {
            const nextIndex = Math.max(0, Math.min(cardIndex - 1, cols[columnIndex].cards.length - 1))
            activeCardColumnIndex = columnIndex
            activeCardIndex = nextIndex
            focusCardDeferred(columnIndex, nextIndex, 10)
        } else {
            activeCardColumnIndex = -1
            activeCardIndex = -1
        }
    }

    function isCardSelected(columnIndex, cardIndex) {
        return !!selectedCardKeys[cardKey(columnIndex, cardIndex)]
    }

    function clearCardSelection() {
        selectedCardKeys = ({})
    }

    function selectedCardCount() {
        return Object.keys(selectedCardKeys).length
    }

    function selectCard(columnIndex, cardIndex, additive) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const cards = (boardColumns[columnIndex] && boardColumns[columnIndex].cards) || []
        if (cardIndex < 0 || cardIndex >= cards.length) return
        const key = cardKey(columnIndex, cardIndex)
        const next = {}
        const includeExisting = !!additive
        if (includeExisting) {
            const existing = Object.keys(selectedCardKeys)
            for (let i = 0; i < existing.length; i++) {
                const current = existing[i]
                if (current !== key) {
                    next[current] = true
                }
            }
            if (!selectedCardKeys[key]) {
                next[key] = true
            }
        } else {
            next[key] = true
        }
        selectedCardKeys = next
    }

    function selectedCardPositions() {
        const selected = []
        for (let c = 0; c < boardColumns.length; c++) {
            const cards = (boardColumns[c] && boardColumns[c].cards) || []
            for (let i = 0; i < cards.length; i++) {
                if (isCardSelected(c, i)) {
                    selected.push({ columnIndex: c, cardIndex: i })
                }
            }
        }
        return selected
    }

    function nextCardPosition(columnIndex, cardIndex, reverse) {
        const flat = []
        for (let c = 0; c < boardColumns.length; c++) {
            const cards = (boardColumns[c] && boardColumns[c].cards) || []
            for (let i = 0; i < cards.length; i++) {
                flat.push({ columnIndex: c, cardIndex: i })
            }
        }
        if (flat.length === 0) {
            return { columnIndex: -1, cardIndex: -1 }
        }
        let current = -1
        for (let i = 0; i < flat.length; i++) {
            if (flat[i].columnIndex === columnIndex && flat[i].cardIndex === cardIndex) {
                current = i
                break
            }
        }
        if (current < 0) {
            return reverse ? flat[flat.length - 1] : flat[0]
        }
        if (reverse) {
            return flat[(current - 1 + flat.length) % flat.length]
        }
        return flat[(current + 1) % flat.length]
    }

    function horizontalCardPosition(columnIndex, cardIndex, direction) {
        let targetColumn = columnIndex + direction
        while (targetColumn >= 0 && targetColumn < boardColumns.length) {
            const cards = (boardColumns[targetColumn] && boardColumns[targetColumn].cards) || []
            if (cards.length > 0) {
                const targetIndex = Math.max(0, Math.min(cardIndex, cards.length - 1))
                return { columnIndex: targetColumn, cardIndex: targetIndex }
            }
            targetColumn += direction
        }
        return { columnIndex: -1, cardIndex: -1 }
    }

    function focusCard(columnIndex, cardIndex) {
        const panel = columnRepeater.itemAt(columnIndex)
        if (!panel || !panel.cardRepeaterRef) return false
        const card = panel.cardRepeaterRef.itemAt(cardIndex)
        if (!card || !card.focusEditor) return false
        card.focusEditor()
        return true
    }

    function focusCardDeferred(columnIndex, cardIndex, attemptsRemaining) {
        const remaining = attemptsRemaining === undefined ? 8 : attemptsRemaining
        if (focusCard(columnIndex, cardIndex)) return true
        if (remaining <= 0) return false
        const board = root
        scheduleLater(function() {
            board.focusCardDeferred(columnIndex, cardIndex, remaining - 1)
        })
        return false
    }

    function firstCardPosition() {
        for (let c = 0; c < boardColumns.length; c++) {
            const cards = (boardColumns[c] && boardColumns[c].cards) || []
            if (cards.length > 0) return { columnIndex: c, cardIndex: 0 }
        }
        return { columnIndex: -1, cardIndex: -1 }
    }

    function lastCardPosition() {
        for (let c = boardColumns.length - 1; c >= 0; c--) {
            const cards = (boardColumns[c] && boardColumns[c].cards) || []
            if (cards.length > 0) return { columnIndex: c, cardIndex: cards.length - 1 }
        }
        return { columnIndex: -1, cardIndex: -1 }
    }

    function focusEntry(fromBottom) {
        const pos = fromBottom ? lastCardPosition() : firstCardPosition()
        if (pos.columnIndex < 0 || pos.cardIndex < 0) {
            keyCatcher.forceActiveFocus()
            return
        }
        selectCard(pos.columnIndex, pos.cardIndex, false)
        activeCardColumnIndex = pos.columnIndex
        activeCardIndex = pos.cardIndex
        focusCardDeferred(pos.columnIndex, pos.cardIndex, 10)
    }

    function cardEditorAt(columnIndex, cardIndex) {
        const panel = columnRepeater.itemAt(columnIndex)
        const card = panel && panel.cardRepeaterRef ? panel.cardRepeaterRef.itemAt(cardIndex) : null
        return card && card.cardEditorRef ? card.cardEditorRef : null
    }

    function findMarkdownLinkRangeAt(text, cursorPos) {
        const source = String(text || "")
        const pos = Math.max(0, Math.min(cursorPos === undefined ? 0 : cursorPos, source.length))
        const re = /\[([^\]]+)\]\(([^)\s]+)\)/g
        let match = re.exec(source)
        while (match) {
            const start = match.index
            const end = start + match[0].length
            if (pos >= start && pos <= end) {
                return { start: start, end: end, href: match[2] || "" }
            }
            match = re.exec(source)
        }
        return null
    }

    function findMarkdownLinkRangeByHref(text, href) {
        const source = String(text || "")
        const targetHref = String(href || "")
        if (targetHref.length === 0) return null
        const re = /\[([^\]]+)\]\(([^)\s]+)\)/g
        let match = re.exec(source)
        while (match) {
            if ((match[2] || "") === targetHref) {
                const start = match.index
                return { start: start, end: start + match[0].length, href: targetHref }
            }
            match = re.exec(source)
        }
        return null
    }

    function editLinkInCard(columnIndex, cardIndex, cursorPos, preferredHref) {
        const editor = cardEditorAt(columnIndex, cardIndex)
        if (!editor || !("text" in editor)) return false
        const source = String(editor.text || "")
        let range = null
        if (preferredHref !== undefined && preferredHref !== null && String(preferredHref).length > 0) {
            range = findMarkdownLinkRangeByHref(source, String(preferredHref))
        }
        if (!range) {
            range = findMarkdownLinkRangeAt(source, cursorPos)
        }
        if (!range) return false
        editor.forceActiveFocus()
        editor.select(range.start, range.end)
        editor.cursorPosition = range.end
        return true
    }

    function openCardContextMenu(columnIndex, cardIndex, rootX, rootY) {
        contextCardColumnIndex = columnIndex
        contextCardIndex = cardIndex
        cardMenu.x = rootX
        cardMenu.y = rootY
        cardMenu.open()
    }

    function cardRenderHtml(text) {
        const html = Cmark.toHtml(text || "", DataStore.pageTitles)
        const singleParagraph = /^<p>([\s\S]*)<\/p>\s*$/.exec(html)
        if (singleParagraph && singleParagraph.length > 1) {
            return singleParagraph[1]
        }
        return html
    }

    function isExternalHttpLink(link) {
        const href = String(link || "")
        return href.indexOf("http://") === 0 || href.indexOf("https://") === 0
    }

    function insertTodoLineInCard(columnIndex, cardIndex, cursorPos) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const cards = (boardColumns[columnIndex] && boardColumns[columnIndex].cards) || []
        if (cardIndex < 0 || cardIndex >= cards.length) return
        const current = String(cards[cardIndex] || "")
        const pos = Math.max(0, Math.min(cursorPos === undefined ? current.length : cursorPos, current.length))
        const insert = "\n☐ "
        const next = current.substring(0, pos) + insert + current.substring(pos)
        updateCardText(columnIndex, cardIndex, next)
        setTodoCard(columnIndex, cardIndex, true, false)
        activeCardColumnIndex = columnIndex
        activeCardIndex = cardIndex
        focusCardDeferred(columnIndex, cardIndex, 10)
        const nextCursor = pos + insert.length
        scheduleLater(function() {
            const editor = cardEditorAt(columnIndex, cardIndex)
            if (!editor || !("cursorPosition" in editor)) return
            editor.cursorPosition = Math.max(0, Math.min(nextCursor, (editor.text || "").length))
        })
    }

    function requestInsertParagraphAboveFromTitle(cursorPos) {
        if (cursorPos !== 0) return false
        if (root.editor && ("insertParagraphAboveBlock" in root.editor)) {
            root.editor.insertParagraphAboveBlock(root.blockIndex)
            return true
        }
        if (root.editor && ("handleEnterPressedAt" in root.editor)) {
            root.editor.handleEnterPressedAt(root.blockIndex)
            return true
        }
        return false
    }

    function moveSelectedCards(toColumn, toCard) {
        if (toColumn < 0 || toColumn >= boardColumns.length) return
        const positions = selectedCardPositions()
        if (positions.length === 0) return

        const cols = cloneColumns(boardColumns)
        const removal = positions.slice().sort(function(a, b) {
            if (a.columnIndex !== b.columnIndex) return b.columnIndex - a.columnIndex
            return b.cardIndex - a.cardIndex
        })
        const moved = []
        for (let i = 0; i < removal.length; i++) {
            const pos = removal[i]
            const cards = cols[pos.columnIndex].cards || []
            if (pos.cardIndex < 0 || pos.cardIndex >= cards.length) continue
            moved.unshift(cards[pos.cardIndex])
            cards.splice(pos.cardIndex, 1)
        }
        const targetCards = cols[toColumn].cards || []
        let insertAt = (toCard === undefined || toCard < 0) ? targetCards.length : toCard
        insertAt = Math.max(0, Math.min(insertAt, targetCards.length))
        const removedBefore = positions.filter(function(pos) {
            return pos.columnIndex === toColumn && pos.cardIndex < insertAt
        }).length
        insertAt = Math.max(0, insertAt - removedBefore)

        for (let i = 0; i < moved.length; i++) {
            targetCards.splice(insertAt + i, 0, moved[i])
        }
        setBoard(cols)

        const nextSelection = {}
        for (let i = 0; i < moved.length; i++) {
            nextSelection[cardKey(toColumn, insertAt + i)] = true
        }
        selectedCardKeys = nextSelection
    }

    function moveCardToAdjacentColumn(columnIndex, cardIndex, direction) {
        const targetColumn = Math.max(0, Math.min(boardColumns.length - 1, columnIndex + direction))
        if (targetColumn === columnIndex) {
            return { columnIndex: columnIndex, cardIndex: cardIndex }
        }
        if (selectedCardCount() > 1 && isCardSelected(columnIndex, cardIndex)) {
            moveSelectedCards(targetColumn, -1)
            const nextSelection = selectedCardPositions()
            if (nextSelection.length > 0) {
                return nextSelection[0]
            }
            return { columnIndex: targetColumn, cardIndex: 0 }
        }

        moveCard(columnIndex, cardIndex, targetColumn, -1)
        const targetCards = (boardColumns[targetColumn] && boardColumns[targetColumn].cards) || []
        const nextCardIndex = Math.max(0, targetCards.length - 1)
        selectCard(targetColumn, nextCardIndex, false)
        return { columnIndex: targetColumn, cardIndex: nextCardIndex }
    }

    function resolveActiveCardPosition() {
        const selected = selectedCardPositions()
        if (selected.length > 0) return selected[0]
        if (activeCardColumnIndex >= 0 && activeCardIndex >= 0) {
            return { columnIndex: activeCardColumnIndex, cardIndex: activeCardIndex }
        }
        return { columnIndex: -1, cardIndex: -1 }
    }

    function moveActiveCardByShortcut(direction) {
        const pos = resolveActiveCardPosition()
        debugLog("shortcut move", "direction=", direction, "active=", activeCardColumnIndex, activeCardIndex, "resolved=", pos.columnIndex, pos.cardIndex)
        if (pos.columnIndex < 0 || pos.cardIndex < 0) return
        const next = moveCardToAdjacentColumn(pos.columnIndex, pos.cardIndex, direction)
        debugLog("shortcut move result", "next=", next.columnIndex, next.cardIndex)
        if (next.columnIndex >= 0 && next.cardIndex >= 0) {
            activeCardColumnIndex = next.columnIndex
            activeCardIndex = next.cardIndex
            const board = root
            scheduleLater(function() {
                board.focusCardDeferred(next.columnIndex, next.cardIndex, 10)
            })
        }
    }

    function addCardAtActiveColumn() {
        const pos = resolveActiveCardPosition()
        const columnIndex = pos.columnIndex >= 0 ? pos.columnIndex : 0
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const cards = ((boardColumns[columnIndex] && boardColumns[columnIndex].cards) || [])
        const nextIndex = cards.length
        debugLog("shortcut addCard", "column=", columnIndex, "nextIndex=", nextIndex)
        addCard(columnIndex)
        activeCardColumnIndex = columnIndex
        activeCardIndex = nextIndex
        const board = root
        scheduleLater(function() {
            board.focusCardDeferred(columnIndex, nextIndex, 10)
        })
    }

    function slashTokenAt(text, cursorPos) {
        const s = text || ""
        const pos = Math.max(0, Math.min(cursorPos === undefined ? s.length : cursorPos, s.length))
        const prefix = s.substring(0, pos)
        const lastSpace = Math.max(prefix.lastIndexOf(" "), prefix.lastIndexOf("\n"), prefix.lastIndexOf("\t"))
        const tokenStart = lastSpace + 1
        if (tokenStart < 0 || tokenStart >= prefix.length) return null
        if (prefix[tokenStart] !== "/") return null
        const filter = prefix.substring(tokenStart + 1)
        return { start: tokenStart, end: pos, filter: filter }
    }

    function closeCardSlashMenu() {
        pendingSlashCardColumn = -1
        pendingSlashCardIndex = -1
        pendingSlashReplaceStart = -1
        pendingSlashReplaceEnd = -1
        cardSlashMenu.close()
    }

    function replaceCardContentRange(columnIndex, cardIndex, start, end, replacement, cursorAfter, keepFocus) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const cards = (boardColumns[columnIndex] && boardColumns[columnIndex].cards) || []
        if (cardIndex < 0 || cardIndex >= cards.length) return
        const current = String(cards[cardIndex] || "")
        const a = Math.max(0, Math.min(start, end))
        const b = Math.max(0, Math.max(start, end))
        const next = current.substring(0, a) + (replacement || "") + current.substring(b)
        debugLog("slash replace", "column=", columnIndex, "card=", cardIndex, "start=", a, "end=", b, "replacement=", replacement)
        const panel = columnRepeater.itemAt(columnIndex)
        const card = panel && panel.cardRepeaterRef ? panel.cardRepeaterRef.itemAt(cardIndex) : null
        const tc = card && card.cardEditorRef ? card.cardEditorRef : null
        if (tc && ("text" in tc)) {
            tc.text = next
        }
        updateCardText(columnIndex, cardIndex, next)
        const nextCursor = cursorAfter === undefined ? (a + (replacement || "").length) : cursorAfter
        const board = root
        scheduleLater(function() {
            if (keepFocus === false) {
                keyCatcher.forceActiveFocus()
                return
            }
            board.focusCardDeferred(columnIndex, cardIndex, 10)
            const panelNow = board.columnRepeater.itemAt(columnIndex)
            const cardNow = panelNow && panelNow.cardRepeaterRef ? panelNow.cardRepeaterRef.itemAt(cardIndex) : null
            const tcNow = cardNow && cardNow.cardEditorRef ? cardNow.cardEditorRef : null
            if (tcNow && ("cursorPosition" in tcNow)) {
                tcNow.cursorPosition = Math.max(0, Math.min(nextCursor, (tcNow.text || "").length))
            }
        })
    }

    function slashReplacementFor(command) {
        if (!command || !command.type) return ""
        if (command.type === "kanban") return ""
        if (command.type === "paragraph") return ""
        if (command.type === "heading") return ""
        if (command.type === "bulleted") return "- "
        if (command.type === "numbered") return "1. "
        if (command.type === "todo") return ""
        if (command.type === "date") return ""
        if (command.type === "datetime") return ""
        if (command.type === "now") return Qt.formatDateTime(new Date(), "yyyy-MM-dd hh:mm")
        if (command.type === "image") return "Image "
        if (command.type === "columns") return "Column "
        if (command.type === "code") return "Code: "
        if (command.type === "quote") return "Quote: "
        if (command.type === "divider") return "────────"
        if (command.type === "toggle") return "▸ "
        if (command.type === "page") return ""
        return ""
    }

    function debugLog() {
        if (!debugKanban) return
        const args = Array.prototype.slice.call(arguments)
        args.unshift("KANBAN:")
        console.log.apply(console, args)
    }

    function serializeBoard() {
        return JSON.stringify({
            name: boardName,
            columns: cloneColumns(boardColumns),
            wrapColumns: wrapColumns
        })
    }

    function normalizeBoard(parsed) {
        const parsedWrap = parsed && parsed.wrapColumns
        const input = parsed && parsed.columns && parsed.columns.length > 0 ? parsed.columns : [
            { title: "To Do", cards: ["Plan project"] }, // i18n-ignore: stored default board; not translated (L2.2)
            { title: "Doing", cards: [] }, // i18n-ignore: stored default board; not translated (L2.2)
            { title: "Done", cards: [] } // i18n-ignore: stored default board; not translated (L2.2)
        ]
        return {
            name: (parsed && typeof parsed.name === "string" && parsed.name.trim().length > 0) ? parsed.name.trim() : "Kanban",
            columns: cloneColumns(input),
            wrapColumns: parsedWrap === undefined ? true : !!parsedWrap
        }
    }

    function loadFromContent() {
        if (!updatingFromModel && root.content === lastSerializedContent) {
            return
        }
        updatingFromModel = true
        try {
            const parsed = JSON.parse(root.content || "")
            const normalized = normalizeBoard(parsed)
            boardName = normalized.name
            boardColumns = normalized.columns
            wrapColumns = normalized.wrapColumns
        } catch (e) {
            const normalized = normalizeBoard(null)
            boardName = normalized.name
            boardColumns = normalized.columns
            wrapColumns = normalized.wrapColumns
        }
        columnCount = boardColumns.length
        lastSerializedContent = serializeBoard()
        clearCardSelection()
        debugLog("loadFromContent", "columns=", columnCount, "wrap=", wrapColumns)
        updatingFromModel = false
    }

    function emitContent() {
        if (updatingFromModel) return
        const next = serializeBoard()
        if (next !== root.content) {
            lastSerializedContent = next
            debugLog("emitContent", "bytes=", next.length, "deltaMs=", Math.round(Date.now() - lastEditMs))
            root.contentEdited(next)
        }
    }

    function scheduleEmitContent() {
        if (updatingFromModel) return
        commitTimer.restart()
    }

    function setBoard(columns) {
        boardColumns = cloneColumns(columns)
        columnCount = boardColumns.length
        lastEditMs = Date.now()
        emitContent()
    }

    function updateColumnTitle(columnIndex, title) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const col = boardColumns[columnIndex]
        if (!col) return
        col.title = String(title || "")
        lastEditMs = Date.now()
        scheduleEmitContent()
    }

    function updateBoardName(name) {
        const next = String(name || "").trim()
        const normalized = next.length > 0 ? next : "Kanban"
        if (boardName === normalized) return
        boardName = normalized
        lastEditMs = Date.now()
        scheduleEmitContent()
    }

    function updateCardText(columnIndex, cardIndex, text) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const col = boardColumns[columnIndex]
        if (!col) return
        const cards = col.cards || []
        if (cardIndex < 0 || cardIndex >= cards.length) return
        cards[cardIndex] = String(text || "")
        lastEditMs = Date.now()
        scheduleEmitContent()
    }

    function addColumn() {
        const cols = cloneColumns(boardColumns)
        cols.push({ title: "New", cards: [""] }) // i18n-ignore: stored column title; not translated (L2.2)
        setBoard(cols)
    }

    function addCard(columnIndex) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        const cols = cloneColumns(boardColumns)
        cols[columnIndex].cards.push("")
        setBoard(cols)
    }

    function removeColumn(columnIndex) {
        if (columnIndex < 0 || columnIndex >= boardColumns.length) return
        if (boardColumns.length <= 1) return
        const cols = cloneColumns(boardColumns)
        cols.splice(columnIndex, 1)
        setBoard(cols)
    }

    function setWrapColumns(wrap) {
        const normalized = !!wrap
        if (wrapColumns === normalized) return
        wrapColumns = normalized
        lastEditMs = Date.now()
        emitContent()
    }

    function moveColumn(fromIndex, toIndex) {
        if (fromIndex < 0 || fromIndex >= boardColumns.length) return
        if (toIndex < 0 || toIndex >= boardColumns.length) return
        if (fromIndex === toIndex) return

        const cols = cloneColumns(boardColumns)
        const moved = cols[fromIndex]
        cols.splice(fromIndex, 1)
        let insertAt = toIndex
        if (fromIndex < toIndex) insertAt -= 1
        insertAt = Math.max(0, Math.min(insertAt, cols.length))
        cols.splice(insertAt, 0, moved)
        setBoard(cols)
    }

    function moveCard(fromColumn, fromCard, toColumn, toCard) {
        if (fromColumn < 0 || fromColumn >= boardColumns.length) return
        if (toColumn < 0 || toColumn >= boardColumns.length) return

        const cols = cloneColumns(boardColumns)
        const fromCards = cols[fromColumn].cards
        const toCards = cols[toColumn].cards

        if (fromCard < 0 || fromCard >= fromCards.length) return

        const moved = fromCards[fromCard]
        fromCards.splice(fromCard, 1)

        let insertAt = (toCard === undefined || toCard < 0) ? toCards.length : toCard
        insertAt = Math.max(0, Math.min(insertAt, toCards.length))
        if (fromColumn === toColumn && insertAt > fromCard) {
            insertAt -= 1
        }

        toCards.splice(insertAt, 0, moved)
        setBoard(cols)
    }

    function beginCardDrag(fromColumn, fromCard) {
        if (!isCardSelected(fromColumn, fromCard)) {
            selectCard(fromColumn, fromCard, false)
        }
        dragFromColumn = fromColumn
        dragFromCard = fromCard
        dragHoverColumn = fromColumn
        dragHoverCard = fromCard
        dragFromSelectedGroup = selectedCardCount() > 1 && isCardSelected(fromColumn, fromCard)
        liveDragCardColumn = fromColumn
        liveDragCardIndex = fromCard
        cardDropCommitted = false
        debugLog("beginCardDrag", "fromColumn=", fromColumn, "fromCard=", fromCard)
    }

    function commitCardDrop(toColumn, toCard) {
        if (cardDropCommitted) return
        if (dragFromColumn < 0 || dragFromCard < 0) return
        debugLog("commitCardDrop", "from=", dragFromColumn, dragFromCard, "to=", toColumn, toCard)
        if (dragFromSelectedGroup) {
            moveSelectedCards(toColumn, toCard)
        } else {
            moveCard(dragFromColumn, dragFromCard, toColumn, toCard)
            clearCardSelection()
        }
        cardDropCommitted = true
        dragHoverColumn = -1
        dragHoverCard = -1
        dragHoverGroup = -1
        dragFromColumn = -1
        dragFromCard = -1
        dragFromSelectedGroup = false
        liveDragCardColumn = -1
        liveDragCardIndex = -1
    }

    function endCardDrag() {
        dragFromColumn = -1
        dragFromCard = -1
        dragHoverColumn = -1
        dragHoverCard = -1
        dragHoverGroup = -1
        dragFromSelectedGroup = false
        liveDragCardColumn = -1
        liveDragCardIndex = -1
        cardDropCommitted = false
        debugLog("endCardDrag")
    }

    function beginGroupDrag(fromGroup) {
        dragFromGroup = fromGroup
        dragHoverGroup = fromGroup
        groupDropCommitted = false
        debugLog("beginGroupDrag", "from=", fromGroup)
    }

    function commitGroupDrop(toGroup) {
        if (groupDropCommitted) return
        if (dragFromGroup < 0) return
        debugLog("commitGroupDrop", "from=", dragFromGroup, "to=", toGroup)
        moveColumn(dragFromGroup, toGroup)
        groupDropCommitted = true
        dragHoverGroup = -1
        dragHoverColumn = -1
    }

    function endGroupDrag() {
        dragFromGroup = -1
        dragHoverGroup = -1
        dragHoverColumn = -1
        groupDropCommitted = false
        debugLog("endGroupDrag")
    }

    function columnIndexAtRootPoint(rootX, rootY, fallbackIndex) {
        for (let i = 0; i < columnRepeater.count; i++) {
            const item = columnRepeater.itemAt(i)
            if (!item) continue
            const p = root.mapToItem(item, rootX, rootY)
            if (p.x >= 0 && p.y >= 0 && p.x <= item.width && p.y <= item.height) {
                return i
            }
        }
        if (dragHoverColumn >= 0) return dragHoverColumn
        return fallbackIndex
    }

    function cardInsertIndexAtRootPoint(columnIndex, rootY) {
        const panel = columnRepeater.itemAt(columnIndex)
        if (!panel || !panel.cardRepeaterRef) return -1
        const count = panel.cardRepeaterRef.count
        if (count <= 0) return 0
        for (let i = 0; i < count; i++) {
            const card = panel.cardRepeaterRef.itemAt(i)
            if (!card) continue
            const p = card.mapToItem(root, 0, 0)
            const middle = p.y + card.height / 2
            if (rootY < middle) return i
        }
        return count
    }

    function resolvedDragCardIndexAfterMove(fromColumn, fromCard, toColumn, toCard) {
        const targetCards = (boardColumns[toColumn] && boardColumns[toColumn].cards) || []
        let insertAt = (toCard === undefined || toCard < 0) ? targetCards.length - 1 : toCard
        if (fromColumn === toColumn && toCard > fromCard) {
            insertAt = toCard - 1
        }
        if (targetCards.length <= 0) return 0
        return Math.max(0, Math.min(insertAt, targetCards.length - 1))
    }

    function maybeLiveReorderCard(toColumn, toCard) {
        if (dragFromSelectedGroup) return
        if (liveDragCardColumn < 0 || liveDragCardIndex < 0) return
        if (toColumn < 0 || toColumn >= boardColumns.length) return
        const fromColumn = liveDragCardColumn
        const fromCard = liveDragCardIndex
        if (toCard < 0) return
        if (toColumn === fromColumn && (toCard === fromCard || toCard === fromCard + 1)) return
        const now = Date.now()
        if (now - lastLiveReorderMs < 28) return
        moveCard(fromColumn, fromCard, toColumn, toCard)
        lastLiveReorderMs = now
        const resolved = resolvedDragCardIndexAfterMove(fromColumn, fromCard, toColumn, toCard)
        liveDragCardColumn = toColumn
        liveDragCardIndex = resolved
        dragFromColumn = toColumn
        dragFromCard = resolved
        selectCard(toColumn, resolved, false)
        activeCardColumnIndex = toColumn
        activeCardIndex = resolved
    }

    function updateCardHoverFromRootPoint(rootX, rootY, fallbackColumn, fallbackCard) {
        const next = columnIndexAtRootPoint(rootX, rootY, fallbackColumn)
        let nextCard = next >= 0 ? cardInsertIndexAtRootPoint(next, rootY) : -1
        if (nextCard < 0 && next === fallbackColumn && fallbackCard !== undefined) {
            nextCard = fallbackCard
        }
        if (next !== dragHoverColumn || nextCard !== dragHoverCard) {
            dragHoverColumn = next
            dragHoverCard = nextCard
            debugLog("cardHover resolved", "target=", next, "card=", nextCard)
        }
        maybeLiveReorderCard(next, nextCard)
        return { columnIndex: next, cardIndex: nextCard }
    }

    function updateGroupHoverFromRootPoint(rootX, rootY, fallbackIndex) {
        const next = columnIndexAtRootPoint(rootX, rootY, fallbackIndex)
        if (next !== dragHoverGroup) {
            dragHoverGroup = next
            debugLog("groupHover resolved", "target=", next)
        }
        return next
    }

    Component.onCompleted: loadFromContent()
    onContentChanged: loadFromContent()

    Timer {
        id: commitTimer
        interval: 120
        repeat: false
        onTriggered: root.emitContent()
    }

    implicitHeight: Math.max(boardViewport.implicitHeight + headerRow.implicitHeight + ThemeManager.spacingLarge * 3, 180)

    Rectangle {
        anchors.fill: parent
        radius: ThemeManager.radiusSmall
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: ThemeManager.spacingSmall
        spacing: ThemeManager.spacingSmall

        RowLayout {
            id: headerRow
            Layout.fillWidth: true

            TextField {
                id: boardNameInput
                text: root.boardName
                placeholderText: qsTr("Kanban")
                activeFocusOnTab: false
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                font.family: ThemeManager.fontFamily
                font.pixelSize: ThemeManager.fontSizeH3
                font.bold: true
                leftPadding: 0
                rightPadding: 0
                topPadding: 0
                bottomPadding: 0
                background: Rectangle {
                    color: "transparent"
                    border.width: 0
                }
                onTextEdited: root.updateBoardName(text)
                Keys.onPressed: function(event) {
                    if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                        event.accepted = true
                        return
                    }
                    if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter) return
                    if (event.modifiers & Qt.ShiftModifier) return
                    const handled = root.requestInsertParagraphAboveFromTitle(cursorPosition)
                    if (handled) {
                        event.accepted = true
                    }
                }
            }

            Item { Layout.fillWidth: true }

            Button {
                text: qsTr("+ Column")
                activeFocusOnTab: false
                onClicked: root.addColumn()
            }

            Button {
                //: Kanban column layout toggle: columns wrap onto new rows, or scroll horizontally
                text: root.wrapColumns ? qsTr("Wrap") : qsTr("Horizontal")
                activeFocusOnTab: false
                onClicked: root.setWrapColumns(!root.wrapColumns)
            }
        }

        Item {
            id: boardViewport
            Layout.fillWidth: true
            implicitHeight: boardFlow.implicitHeight

            Flickable {
                id: boardScroller
                anchors.fill: parent
                clip: true
                interactive: !root.wrapColumns
                boundsBehavior: Flickable.StopAtBounds
                contentWidth: boardFlow.width
                contentHeight: boardFlow.implicitHeight

                Flow {
                    id: boardFlow
                    x: 0
                    y: 0
                    width: root.wrapColumns
                           ? boardScroller.width
                           : Math.max(boardScroller.width,
                                      root.columnCount * (root.columnWidthEstimate + spacing) + spacing)
                    spacing: ThemeManager.spacingSmall

                    Repeater {
                        id: columnRepeater
                        model: root.columnCount

                        delegate: Rectangle {
                            id: columnPanel
                            required property int index
                            readonly property bool cardHover: root.dragFromCard >= 0 && root.dragHoverColumn === index
                            readonly property bool groupHover: root.dragFromGroup >= 0 && root.dragHoverGroup === index
                            property var cardRepeaterRef: null
                            property real dragStartX: 0
                            property real dragStartY: 0

                            width: root.columnWidthEstimate
                            implicitHeight: columnBody.implicitHeight + ThemeManager.spacingMedium * 2
                            radius: ThemeManager.radiusSmall
                            color: ThemeManager.background
                            border.width: (cardHover || groupHover) ? 2 : 1
                            border.color: cardHover ? ThemeManager.accent : (groupHover ? ThemeManager.textSecondary : ThemeManager.border)
                            Drag.active: groupDragHandler.active
                            Drag.source: columnPanel
                            Drag.hotSpot.x: width / 2
                            Drag.hotSpot.y: 12
                            Drag.keys: ["kanban-column"]

                            DropArea {
                                id: groupDropArea
                                anchors.fill: parent
                                keys: ["kanban-column"]
                                z: -1
                                onEntered: function(drag) {
                                    if (root.dragFromGroup >= 0) {
                                        root.dragHoverGroup = columnPanel.index
                                        root.debugLog("groupDrop entered", "target=", columnPanel.index)
                                    }
                                }
                                onExited: function(drag) {
                                    if (root.dragHoverGroup === columnPanel.index) {
                                        root.dragHoverGroup = -1
                                        root.debugLog("groupDrop exited", "target=", columnPanel.index)
                                    }
                                }
                                onDropped: function(drop) {
                                    root.debugLog("groupDrop dropped", "target=", columnPanel.index)
                                    root.commitGroupDrop(columnPanel.index)
                                }
                            }

                            ColumnLayout {
                                id: columnBody
                                anchors.fill: parent
                                anchors.margins: ThemeManager.spacingSmall
                                spacing: ThemeManager.spacingSmall

                                RowLayout {
                                    Layout.fillWidth: true

                                    Rectangle {
                                        width: 18
                                        height: 28
                                        radius: ThemeManager.radiusSmall
                                        color: groupDragHandler.active ? ThemeManager.accentLight : ThemeManager.surfaceHover

                                        Text {
                                            anchors.centerIn: parent
                                            text: "⋮⋮"
                                            color: ThemeManager.textMuted
                                            font.pixelSize: ThemeManager.fontSizeSmall
                                        }

                                        DragHandler {
                                            id: groupDragHandler
                                            target: columnPanel
                                            onActiveChanged: {
                                                if (active) {
                                                    columnPanel.dragStartX = columnPanel.x
                                                    columnPanel.dragStartY = columnPanel.y
                                                    root.beginGroupDrag(columnPanel.index)
                                                    const pressPosInRoot = parent.mapToItem(root,
                                                        groupDragHandler.centroid.pressPosition.x,
                                                        groupDragHandler.centroid.pressPosition.y)
                                                    root.updateGroupHoverFromRootPoint(pressPosInRoot.x, pressPosInRoot.y, columnPanel.index)
                                                } else {
                                                    const releasePosInRoot = parent.mapToItem(root,
                                                        groupDragHandler.centroid.position.x,
                                                        groupDragHandler.centroid.position.y)
                                                    const resolvedTarget = root.updateGroupHoverFromRootPoint(releasePosInRoot.x, releasePosInRoot.y, columnPanel.index)
                                                    if (!root.groupDropCommitted && resolvedTarget >= 0) {
                                                        root.commitGroupDrop(resolvedTarget)
                                                    }
                                                    columnPanel.x = columnPanel.dragStartX
                                                    columnPanel.y = columnPanel.dragStartY
                                                    root.endGroupDrag()
                                                }
                                            }
                                            onTranslationChanged: {
                                                if (!active) return
                                                const movePosInRoot = parent.mapToItem(root,
                                                    groupDragHandler.centroid.position.x,
                                                    groupDragHandler.centroid.position.y)
                                                root.updateGroupHoverFromRootPoint(movePosInRoot.x, movePosInRoot.y, columnPanel.index)
                                            }
                                        }
                                    }

                                    TextField {
                                        id: columnTitleInput
                                        Layout.fillWidth: true
                                        activeFocusOnTab: false
                                        hoverEnabled: true
                                        text: ((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].title) || "")
                                        placeholderText: qsTr("Column")
                                        color: ThemeManager.text
                                        placeholderTextColor: ThemeManager.textMuted
                                        background: Rectangle {
                                            color: "transparent"
                                            radius: ThemeManager.radiusSmall
                                            border.width: (columnTitleInput.hovered && !columnTitleInput.activeFocus) ? 1 : 0
                                            border.color: ThemeManager.border
                                        }
                                        onTextEdited: root.updateColumnTitle(index, text)
                                        onActiveFocusChanged: {
                                            if (activeFocus) root.blockFocused()
                                        }
                                    }

                                    Button {
                                        text: qsTr("+ Card")
                                        activeFocusOnTab: false
                                        onClicked: root.addCard(index)
                                    }

                                    TapHandler {
                                        enabled: !root._mobilePlatform
                                        acceptedButtons: Qt.RightButton
                                        onTapped: function(eventPoint) {
                                            root.contextColumnIndex = columnPanel.index
                                            const p = this.parent.mapToItem(root, eventPoint.position.x, eventPoint.position.y)
                                            columnMenu.x = p.x
                                            columnMenu.y = p.y
                                            columnMenu.open()
                                        }
                                    }

                                    TapHandler {
                                        enabled: root._mobilePlatform
                                        acceptedButtons: Qt.LeftButton
                                        longPressThreshold: 900
                                        onLongPressed: function(eventPoint) {
                                            root.contextColumnIndex = columnPanel.index
                                            const p = this.parent.mapToItem(root, eventPoint.position.x, eventPoint.position.y)
                                            columnMenu.x = p.x
                                            columnMenu.y = p.y
                                            columnMenu.open()
                                        }
                                    }
                                }

                                DropArea {
                                    id: columnDropArea
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    implicitHeight: cardsColumn.implicitHeight
                                    keys: ["kanban-card"]

                                    onEntered: function(drag) {
                                        if (root.dragFromCard >= 0) {
                                            root.dragHoverColumn = columnPanel.index
                                            root.debugLog("cardDrop entered", "target=", columnPanel.index)
                                        }
                                    }
                                    onExited: function(drag) {
                                        if (root.dragHoverColumn === columnPanel.index) {
                                            root.dragHoverColumn = -1
                                            root.debugLog("cardDrop exited", "target=", columnPanel.index)
                                        }
                                    }
                                    onDropped: function(drop) {
                                        root.debugLog("cardDrop dropped", "target=", columnPanel.index)
                                        root.commitCardDrop(columnPanel.index, -1)
                                    }

                                    Column {
                                        id: cardsColumn
                                        width: parent.width
                                        spacing: ThemeManager.spacingSmall
                                        move: Transition {
                                            NumberAnimation {
                                                properties: "x,y"
                                                duration: 120
                                                easing.type: Easing.OutCubic
                                            }
                                        }

                                        Repeater {
                                            Component.onCompleted: columnPanel.cardRepeaterRef = this
                                            model: ((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].cards) || [])

                                            delegate: Rectangle {
                                                id: cardFrame
                                                required property int index
                                                required property var modelData
                                                readonly property int cardIndex: index
                                                readonly property bool selected: root.isCardSelected(columnPanel.index, cardIndex)
                                                readonly property int headingLevel: root.headingLevelForCard(columnPanel.index, cardIndex)
                                                readonly property bool todoMode: root.isTodoCard(columnPanel.index, cardIndex, cardEditor.text)
                                                readonly property bool todoChecked: root.isTodoCheckedCard(columnPanel.index, cardIndex, cardEditor.text)
                                                readonly property bool draggingCard: cardDragHandler.active || mobileCardDragHandler.active
                                                property real dragStartX: 0
                                                property real dragStartY: 0
                                                property var cardEditorRef: cardEditor
                                                function focusEditor() {
                                                    cardEditor.forceActiveFocus()
                                                }
                                                function openCardMenuAtPoint(point) {
                                                    const p = cardFrame.mapToItem(root, point.position.x, point.position.y)
                                                    root.openCardContextMenu(columnPanel.index, cardFrame.cardIndex, p.x, p.y)
                                                }

                                                width: cardsColumn.width
                                                implicitHeight: (cardRendered.visible ? cardRendered.implicitHeight : cardEditor.implicitHeight)
                                                                + dragBar.height + ThemeManager.spacingSmall * 2
                                                radius: ThemeManager.radiusSmall
                                                color: ThemeManager.surface
                                                border.width: selected ? 2 : 1
                                                border.color: selected ? ThemeManager.accent : ThemeManager.border
                                                z: cardFrame.draggingCard ? 100 : 0
                                                opacity: cardFrame.draggingCard ? 0.92 : 1.0

                                                Behavior on y {
                                                    enabled: !cardFrame.draggingCard
                                                    NumberAnimation {
                                                        objectName: "kanbanCardDisplaceYAnimation"
                                                        duration: 140
                                                        easing.type: Easing.OutCubic
                                                    }
                                                }

                                                Drag.active: cardFrame.draggingCard
                                                Drag.source: cardFrame
                                                Drag.hotSpot.x: width / 2
                                                Drag.hotSpot.y: dragBar.height / 2
                                                Drag.keys: ["kanban-card"]

                                                TapHandler {
                                                    acceptedButtons: Qt.LeftButton
                                                    acceptedModifiers: Qt.ControlModifier | Qt.MetaModifier
                                                    onTapped: function(eventPoint) {
                                                        const additive = !!(eventPoint.modifiers & Qt.ControlModifier) ||
                                                                         !!(eventPoint.modifiers & Qt.MetaModifier)
                                                        root.selectCard(columnPanel.index, cardFrame.cardIndex, additive)
                                                        root.preserveSelectionOnNextFocus = true
                                                        root.activeCardColumnIndex = columnPanel.index
                                                        root.activeCardIndex = cardFrame.cardIndex
                                                    }
                                                }

                                                TapHandler {
                                                    enabled: !root._mobilePlatform
                                                    acceptedButtons: Qt.RightButton
                                                    onTapped: function(eventPoint) {
                                                        cardFrame.openCardMenuAtPoint(eventPoint)
                                                    }
                                                }

                                                TapHandler {
                                                    enabled: root._mobilePlatform
                                                    acceptedButtons: Qt.LeftButton
                                                    longPressThreshold: 900
                                                    onTapped: function(eventPoint) {
                                                        root.selectCard(columnPanel.index, cardFrame.cardIndex, false)
                                                        root.preserveSelectionOnNextFocus = false
                                                        root.activeCardColumnIndex = columnPanel.index
                                                        root.activeCardIndex = cardFrame.cardIndex
                                                    }
                                                    onLongPressed: function(eventPoint) {
                                                        root.selectCard(columnPanel.index, cardFrame.cardIndex, false)
                                                        root.activeCardColumnIndex = columnPanel.index
                                                        root.activeCardIndex = cardFrame.cardIndex
                                                        cardFrame.openCardMenuAtPoint(eventPoint)
                                                    }
                                                }

                                                Rectangle {
                                                    id: dragBar
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.top: parent.top
                                                    anchors.leftMargin: 2
                                                    anchors.rightMargin: 2
                                                    anchors.topMargin: 2
                                                    height: 14
                                                    radius: ThemeManager.radiusSmall
                                                    color: cardFrame.draggingCard ? ThemeManager.accentLight : ThemeManager.surfaceHover

                                                    DragHandler {
                                                        id: cardDragHandler
                                                        target: null
                                                        enabled: !AndroidUtils.isAndroid()
                                                        onActiveChanged: {
                                                            if (active) {
                                                                root.beginCardDrag(columnPanel.index, cardFrame.cardIndex)
                                                                const pressPosInRoot = dragBar.mapToItem(root,
                                                                    cardDragHandler.centroid.pressPosition.x,
                                                                    cardDragHandler.centroid.pressPosition.y)
                                                                root.updateCardHoverFromRootPoint(
                                                                    pressPosInRoot.x,
                                                                    pressPosInRoot.y,
                                                                    columnPanel.index,
                                                                    cardFrame.cardIndex)
                                                            } else {
                                                                const releasePosInRoot = dragBar.mapToItem(root,
                                                                    cardDragHandler.centroid.position.x,
                                                                    cardDragHandler.centroid.position.y)
                                                                const resolvedTarget = root.updateCardHoverFromRootPoint(
                                                                    releasePosInRoot.x,
                                                                    releasePosInRoot.y,
                                                                    columnPanel.index,
                                                                    cardFrame.cardIndex)
                                                                root.debugLog("cardDrag release",
                                                                    "x=", Math.round(releasePosInRoot.x),
                                                                    "y=", Math.round(releasePosInRoot.y),
                                                                    "hover=", root.dragHoverColumn,
                                                                    "resolved=", resolvedTarget.columnIndex, resolvedTarget.cardIndex)
                                                                if (!root.cardDropCommitted && resolvedTarget.columnIndex >= 0) {
                                                                    root.commitCardDrop(resolvedTarget.columnIndex, resolvedTarget.cardIndex)
                                                                }
                                                                root.endCardDrag()
                                                            }
                                                        }
                                                        onTranslationChanged: {
                                                            if (!active) return
                                                            const movePosInRoot = dragBar.mapToItem(root,
                                                                cardDragHandler.centroid.position.x,
                                                                cardDragHandler.centroid.position.y)
                                                            root.updateCardHoverFromRootPoint(
                                                                movePosInRoot.x,
                                                                movePosInRoot.y,
                                                                columnPanel.index,
                                                                cardFrame.cardIndex)
                                                        }
                                                    }

                                                    TapHandler {
                                                        acceptedButtons: Qt.LeftButton
                                                        onTapped: function(eventPoint) {
                                                            const additive = !!(eventPoint.modifiers & Qt.ControlModifier) ||
                                                                             !!(eventPoint.modifiers & Qt.MetaModifier)
                                                            root.selectCard(columnPanel.index, cardFrame.cardIndex, additive)
                                                            root.preserveSelectionOnNextFocus = additive
                                                            root.activeCardColumnIndex = columnPanel.index
                                                            root.activeCardIndex = cardFrame.cardIndex
                                                            cardEditor.forceActiveFocus()
                                                        }
                                                    }
                                                }

                                                DragHandler {
                                                    id: mobileCardDragHandler
                                                    target: null
                                                    enabled: AndroidUtils.isAndroid() && !cardEditor.activeFocus
                                                    onActiveChanged: {
                                                        if (active) {
                                                            root.beginCardDrag(columnPanel.index, cardFrame.cardIndex)
                                                            const pressPosInRoot = cardFrame.mapToItem(root,
                                                                mobileCardDragHandler.centroid.pressPosition.x,
                                                                mobileCardDragHandler.centroid.pressPosition.y)
                                                            root.updateCardHoverFromRootPoint(
                                                                pressPosInRoot.x,
                                                                pressPosInRoot.y,
                                                                columnPanel.index,
                                                                cardFrame.cardIndex)
                                                        } else {
                                                            const releasePosInRoot = cardFrame.mapToItem(root,
                                                                mobileCardDragHandler.centroid.position.x,
                                                                mobileCardDragHandler.centroid.position.y)
                                                            const resolvedTarget = root.updateCardHoverFromRootPoint(
                                                                releasePosInRoot.x,
                                                                releasePosInRoot.y,
                                                                columnPanel.index,
                                                                cardFrame.cardIndex)
                                                            if (!root.cardDropCommitted && resolvedTarget.columnIndex >= 0) {
                                                                root.commitCardDrop(resolvedTarget.columnIndex, resolvedTarget.cardIndex)
                                                            }
                                                            root.endCardDrag()
                                                        }
                                                    }
                                                    onTranslationChanged: {
                                                        if (!active) return
                                                        const movePosInRoot = cardFrame.mapToItem(root,
                                                            mobileCardDragHandler.centroid.position.x,
                                                            mobileCardDragHandler.centroid.position.y)
                                                        root.updateCardHoverFromRootPoint(
                                                            movePosInRoot.x,
                                                            movePosInRoot.y,
                                                            columnPanel.index,
                                                            cardFrame.cardIndex)
                                                    }
                                                }

                                                TextEdit {
                                                    id: cardRendered
                                                    objectName: "kanbanCardRendered"
                                                    anchors.left: todoToggle.visible ? todoToggle.right : parent.left
                                                    anchors.right: parent.right
                                                    anchors.top: dragBar.bottom
                                                    anchors.margins: ThemeManager.spacingSmall
                                                    visible: !cardEditor.activeFocus && cardEditor.text.indexOf("](") >= 0
                                                    textFormat: TextEdit.RichText
                                                    text: root.cardRenderHtml(cardEditor.text || "")
                                                    color: ThemeManager.text
                                                    wrapMode: TextEdit.Wrap
                                                    readOnly: true
                                                    selectByMouse: false

                                                    MouseArea {
                                                        id: cardRenderedMouse
                                                        anchors.fill: parent
                                                        hoverEnabled: !root._mobilePlatform
                                                        cursorShape: overLink ? Qt.PointingHandCursor : Qt.IBeamCursor

                                                        property bool overLink: false

                                                        function rawLinkSpan(href) {
                                                            return LinkInteraction.markdownLinkSpan(cardEditor.text, href)
                                                        }

                                                        onPositionChanged: function(mouse) {
                                                            const href = cardRendered.linkAt(mouse.x, mouse.y) || ""
                                                            const span = href !== "" ? rawLinkSpan(href) : null
                                                            cardRenderedMouse.overLink = href !== ""
                                                            if (!span) {
                                                                cardLinkToolTip.clear()
                                                                return
                                                            }
                                                            cardLinkToolTip.track(columnPanel.index + ":" + cardFrame.cardIndex + ":" + span.start,
                                                                                  cardRendered.mapToItem(root, mouse.x, mouse.y))
                                                        }

                                                        onExited: {
                                                            cardRenderedMouse.overLink = false
                                                            cardLinkToolTip.clear()
                                                        }

                                                        onClicked: function(mouse) {
                                                            cardLinkToolTip.clear()
                                                            const href = cardRendered.linkAt(mouse.x, mouse.y) || ""
                                                            const ctrl = !!(mouse.modifiers & Qt.ControlModifier) || !!(mouse.modifiers & Qt.MetaModifier)
                                                            const span = ctrl && href !== "" ? rawLinkSpan(href) : null
                                                            if (!ctrl && !root._mobilePlatform && LinkInteraction.isPageLink(href) &&
                                                                root.editor && ("navigateToPage" in root.editor)) {
                                                                root.editor.navigateToPage(href.substring("zinc://page/".length))
                                                                return
                                                            }
                                                            if (!ctrl && !root._mobilePlatform && LinkInteraction.isExternalHttpLink(href) &&
                                                                root.editor && ("externalLinkRequested" in root.editor)) {
                                                                root.editor.externalLinkRequested(href)
                                                                return
                                                            }
                                                            cardEditor.forceActiveFocus()
                                                            if (span) cardEditor.select(span.start, span.end)
                                                        }
                                                    }
                                                }

                                                TextEdit {
                                                    id: cardEditor
                                                    objectName: "kanbanCardEditor"
                                                    anchors.left: todoToggle.visible ? todoToggle.right : parent.left
                                                    anchors.right: parent.right
                                                    anchors.top: dragBar.bottom
                                                    anchors.margins: ThemeManager.spacingSmall

                                                    text: cardFrame.modelData || ""
                                                    color: ThemeManager.text
                                                    font.family: ThemeManager.fontFamily
                                                    font.pixelSize: cardFrame.headingLevel === 1 ? ThemeManager.fontSizeH2 :
                                                                    (cardFrame.headingLevel === 2 ? ThemeManager.fontSizeH3 : ThemeManager.fontSizeNormal)
                                                    font.bold: cardFrame.headingLevel > 0
                                                    font.strikeout: cardFrame.todoChecked
                                                    wrapMode: TextEdit.Wrap
                                                    selectByMouse: true
                                                    persistentSelection: true
                                                    visible: !cardRendered.visible

                                                    onTextChanged: {
                                                        if (!activeFocus) return
                                                        root.updateCardText(columnPanel.index, cardFrame.cardIndex, text)
                                                        const token = root.slashTokenAt(text, cursorPosition)
                                                        const wantsSlash = token !== null && token.end >= token.start + 1
                                                        if (wantsSlash) {
                                                            root.debugLog("slash token", "column=", columnPanel.index, "card=", cardFrame.cardIndex, "filter=", token.filter)
                                                            root.pendingSlashCardColumn = columnPanel.index
                                                            root.pendingSlashCardIndex = cardFrame.cardIndex
                                                            root.pendingSlashReplaceStart = token.start
                                                            root.pendingSlashReplaceEnd = token.end
                                                            cardSlashMenu.currentBlockIndex = 0
                                                            cardSlashMenu.filterText = token.filter || ""
                                                            const rect = cursorRectangle
                                                            const p = cardEditor.mapToItem(root, rect.x, rect.y + rect.height)
                                                            cardSlashMenu.desiredX = p.x
                                                            cardSlashMenu.desiredY = p.y + ThemeManager.spacingSmall
                                                            cardSlashMenu.open()
                                                        } else if (root.pendingSlashCardColumn === columnPanel.index &&
                                                                   root.pendingSlashCardIndex === cardFrame.cardIndex) {
                                                            root.closeCardSlashMenu()
                                                        }
                                                    }

                                                    onActiveFocusChanged: {
                                                        if (activeFocus) {
                                                            root.activeCardColumnIndex = columnPanel.index
                                                            root.activeCardIndex = cardFrame.cardIndex
                                                            if (root.preserveSelectionOnNextFocus) {
                                                                root.preserveSelectionOnNextFocus = false
                                                            } else {
                                                                root.selectCard(columnPanel.index, cardFrame.cardIndex, false)
                                                            }
                                                            root.blockFocused()
                                                        }
                                                    }

                                                    Keys.onReturnPressed: function(event) {
                                                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                                            event.accepted = true
                                                            return
                                                        }
                                                        const ctrl = !!(event.modifiers & Qt.ControlModifier) || !!(event.modifiers & Qt.MetaModifier)
                                                        if (!ctrl) {
                                                            event.accepted = false
                                                        }
                                                    }

                                                    Keys.onPressed: function(event) {
                                                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                                            event.accepted = true
                                                            return
                                                        }
                                                        const ctrl = !!(event.modifiers & Qt.ControlModifier) || !!(event.modifiers & Qt.MetaModifier)
                                                        if (!ctrl && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                                                            if (event.modifiers & Qt.ShiftModifier) {
                                                                if (cardFrame.todoMode) {
                                                                    event.accepted = true
                                                                    root.insertTodoLineInCard(columnPanel.index, cardFrame.cardIndex, cursorPosition)
                                                                } else {
                                                                    event.accepted = false
                                                                }
                                                            } else {
                                                                event.accepted = true
                                                                root.enterPressed()
                                                            }
                                                            return
                                                        }
                                                        if (!ctrl && !(event.modifiers & Qt.AltModifier)) {
                                                            const atStart = cursorPosition <= 0
                                                            const atEnd = cursorPosition >= (text || "").length
                                                            const rect = ("positionToRectangle" in cardEditor)
                                                                ? cardEditor.positionToRectangle(Math.max(0, cursorPosition))
                                                                : cardEditor.cursorRectangle
                                                            const contentH = ("contentHeight" in cardEditor) ? cardEditor.contentHeight : cardEditor.height
                                                            const atTopLine = rect.y <= 0.5
                                                            const atBottomLine = (rect.y + rect.height) >= (contentH - 0.5)

                                                            if (event.key === Qt.Key_Up && atTopLine) {
                                                                const prev = root.nextCardPosition(columnPanel.index, cardFrame.cardIndex, true)
                                                                if (prev.columnIndex >= 0 && prev.cardIndex >= 0) {
                                                                    event.accepted = true
                                                                    root.selectCard(prev.columnIndex, prev.cardIndex, false)
                                                                    root.focusCardDeferred(prev.columnIndex, prev.cardIndex, 10)
                                                                    return
                                                                }
                                                            }
                                                            if (event.key === Qt.Key_Down && atBottomLine) {
                                                                const nextDown = root.nextCardPosition(columnPanel.index, cardFrame.cardIndex, false)
                                                                if (nextDown.columnIndex >= 0 && nextDown.cardIndex >= 0) {
                                                                    event.accepted = true
                                                                    root.selectCard(nextDown.columnIndex, nextDown.cardIndex, false)
                                                                    root.focusCardDeferred(nextDown.columnIndex, nextDown.cardIndex, 10)
                                                                    return
                                                                }
                                                            }
                                                            if (event.key === Qt.Key_Left && atStart) {
                                                                const left = root.horizontalCardPosition(columnPanel.index, cardFrame.cardIndex, -1)
                                                                if (left.columnIndex >= 0 && left.cardIndex >= 0) {
                                                                    event.accepted = true
                                                                    root.selectCard(left.columnIndex, left.cardIndex, false)
                                                                    root.focusCardDeferred(left.columnIndex, left.cardIndex, 10)
                                                                    return
                                                                }
                                                            }
                                                            if (event.key === Qt.Key_Right && atEnd) {
                                                                const right = root.horizontalCardPosition(columnPanel.index, cardFrame.cardIndex, 1)
                                                                if (right.columnIndex >= 0 && right.cardIndex >= 0) {
                                                                    event.accepted = true
                                                                    root.selectCard(right.columnIndex, right.cardIndex, false)
                                                                    root.focusCardDeferred(right.columnIndex, right.cardIndex, 10)
                                                                    return
                                                                }
                                                            }
                                                        }
                                                        if (ctrl && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                                                            event.accepted = true
                                                            root.activeCardColumnIndex = columnPanel.index
                                                            root.activeCardIndex = cardFrame.cardIndex
                                                            root.addCardAtActiveColumn()
                                                            return
                                                        }
                                                        if (ctrl && (event.key === Qt.Key_Left || event.key === Qt.Key_Right)) {
                                                            const direction = event.key === Qt.Key_Left ? -1 : 1
                                                            event.accepted = true
                                                            const next = root.moveCardToAdjacentColumn(columnPanel.index, cardFrame.cardIndex, direction)
                                                            if (next.columnIndex >= 0 && next.cardIndex >= 0) {
                                                                root.activeCardColumnIndex = next.columnIndex
                                                                root.activeCardIndex = next.cardIndex
                                                                root.debugLog("keys move", "from=", columnPanel.index, cardFrame.cardIndex, "to=", next.columnIndex, next.cardIndex)
                                                                root.focusCardDeferred(next.columnIndex, next.cardIndex, 10)
                                                            }
                                                            return
                                                        }
                                                        if (ctrl && event.key === Qt.Key_E) {
                                                            event.accepted = root.editLinkInCard(
                                                                columnPanel.index,
                                                                cardFrame.cardIndex,
                                                                cursorPosition)
                                                            return
                                                        }
                                                        if ((event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) &&
                                                            !(event.modifiers & Qt.ControlModifier) &&
                                                            !(event.modifiers & Qt.AltModifier)) {
                                                            const reverse = (event.key === Qt.Key_Backtab) || !!(event.modifiers & Qt.ShiftModifier)
                                                            const next = root.nextCardPosition(columnPanel.index, cardFrame.cardIndex, reverse)
                                                            event.accepted = true
                                                            if (next.columnIndex >= 0 && next.cardIndex >= 0) {
                                                                const board = root
                                                                scheduleLater(function() {
                                                                    board.selectCard(next.columnIndex, next.cardIndex, false)
                                                                    board.focusCard(next.columnIndex, next.cardIndex)
                                                                })
                                                            }
                                                            return
                                                        }
                                                        if (event.key === Qt.Key_Backspace &&
                                                            text.length === 0) {
                                                            event.accepted = true
                                                            root.removeCard(columnPanel.index, cardFrame.cardIndex)
                                                        }
                                                    }

                                                    Keys.onShortcutOverride: function(event) {
                                                        const ctrl = !!(event.modifiers & Qt.ControlModifier) || !!(event.modifiers & Qt.MetaModifier)
                                                        if ((event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) &&
                                                            !(event.modifiers & Qt.ControlModifier) &&
                                                            !(event.modifiers & Qt.AltModifier)) {
                                                            event.accepted = true
                                                            return
                                                        }
                                                        if (ctrl && (event.key === Qt.Key_Left || event.key === Qt.Key_Right ||
                                                                     event.key === Qt.Key_E)) {
                                                            event.accepted = true
                                                        }
                                                    }
                                                }

                                                Rectangle {
                                                    id: todoToggle
                                                    visible: cardFrame.todoMode
                                                    width: 18
                                                    height: 18
                                                    anchors.left: parent.left
                                                    anchors.top: dragBar.bottom
                                                    anchors.leftMargin: ThemeManager.spacingSmall
                                                    anchors.topMargin: ThemeManager.spacingSmall
                                                    radius: ThemeManager.radiusSmall
                                                    color: cardFrame.todoChecked ? ThemeManager.accent : "transparent"
                                                    border.width: cardFrame.todoChecked ? 0 : 2
                                                    border.color: ThemeManager.border

                                                    Text {
                                                        anchors.centerIn: parent
                                                        text: "✓"
                                                        color: "white"
                                                        font.pixelSize: 12
                                                        font.bold: true
                                                        visible: cardFrame.todoChecked
                                                    }

                                                    MouseArea {
                                                        anchors.fill: parent
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: root.toggleTodoPrefix(columnPanel.index, cardFrame.cardIndex, !cardFrame.todoChecked)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

        }
    }

    LinkHoverToolTip {
        id: cardLinkToolTip
        objectName: "cardLinkHoverToolTip"
        parent: root
    }

    SlashMenu {
        id: cardSlashMenu
        property bool filteredKanban: false
        onOpened: {
            if (!filteredKanban && commands && commands.length > 0) {
                commands = commands.filter(function(cmd) { return cmd.type !== "kanban" })
                updateFilteredCommands()
                filteredKanban = true
            }
        }
        onCommandSelected: function(command) {
            root.debugLog("slash command selected", command ? command.type : "none",
                          "pending=", root.pendingSlashCardColumn, root.pendingSlashCardIndex,
                          root.pendingSlashReplaceStart, root.pendingSlashReplaceEnd)
            if (!command || command.type === "kanban") {
                root.closeCardSlashMenu()
                return
            }
            if (root.pendingSlashCardColumn < 0 || root.pendingSlashCardIndex < 0 ||
                root.pendingSlashReplaceStart < 0 || root.pendingSlashReplaceEnd < 0) {
                root.closeCardSlashMenu()
                return
            }
            if (command.type === "heading") {
                root.setHeadingLevelForCard(root.pendingSlashCardColumn, root.pendingSlashCardIndex, command.level || 1)
                root.replaceCardContentRange(
                    root.pendingSlashCardColumn,
                    root.pendingSlashCardIndex,
                    root.pendingSlashReplaceStart,
                    root.pendingSlashReplaceEnd,
                    "")
                root.closeCardSlashMenu()
                return
            }
            if (command.type === "paragraph") {
                root.setHeadingLevelForCard(root.pendingSlashCardColumn, root.pendingSlashCardIndex, 0)
            }
            if (command.type === "todo") {
                root.setTodoCard(root.pendingSlashCardColumn, root.pendingSlashCardIndex, true, false)
                root.replaceCardContentRange(
                    root.pendingSlashCardColumn,
                    root.pendingSlashCardIndex,
                    root.pendingSlashReplaceStart,
                    root.pendingSlashReplaceEnd,
                    "")
                root.closeCardSlashMenu()
                return
            }
            if (command.type === "date" || command.type === "datetime") {
                root.debugLog("slash date picker open", "includeTime=", command.type === "datetime")
                root.pendingSlashDateIncludeTime = command.type === "datetime"
                cardDatePicker.selectedDate = new Date()
                cardDatePicker.includeTime = root.pendingSlashDateIncludeTime
                cardDatePicker.open()
                cardSlashMenu.close()
                return
            }
            if (command.type === "page") {
                root.debugLog("slash page picker open")
                const available = (root.editor && ("availablePages" in root.editor)) ? (root.editor.availablePages || []) : []
                cardPagePicker.availablePages = available
                cardPagePicker.queryText = ""
                cardPagePicker.openAt(cardSlashMenu.desiredX, cardSlashMenu.desiredY, "")
                cardSlashMenu.close()
                return
            }
            const replacement = root.slashReplacementFor(command)
            root.replaceCardContentRange(
                root.pendingSlashCardColumn,
                root.pendingSlashCardIndex,
                root.pendingSlashReplaceStart,
                root.pendingSlashReplaceEnd,
                replacement)
            root.closeCardSlashMenu()
        }
    }

    InlinePagePickerPopup {
        id: cardPagePicker
        parent: root
        z: 20000
        availablePages: (root.editor && ("availablePages" in root.editor)) ? (root.editor.availablePages || []) : []
        parentPageId: (root.editor && ("pageId" in root.editor)) ? (root.editor.pageId || "") : ""
        onPageSelected: function(pageId, pageTitle) {
            if (root.pendingSlashCardColumn < 0 || root.pendingSlashCardIndex < 0) return
            const replacement = "[" + (pageTitle || "Untitled") + "](zinc://page/" + (pageId || "") + ")"
            root.replaceCardContentRange(
                root.pendingSlashCardColumn,
                root.pendingSlashCardIndex,
                root.pendingSlashReplaceStart,
                root.pendingSlashReplaceEnd,
                replacement,
                undefined,
                false)
            root.closeCardSlashMenu()
        }
    }

    DatePickerPopup {
        id: cardDatePicker
        parent: root
        onAccepted: function(selectedDate) {
            if (root.pendingSlashCardColumn < 0 || root.pendingSlashCardIndex < 0) return
            const replacement = root.pendingSlashDateIncludeTime
                ? Qt.formatDateTime(selectedDate, "yyyy-MM-dd hh:mm")
                : Qt.formatDate(selectedDate, "yyyy-MM-dd")
            root.replaceCardContentRange(
                root.pendingSlashCardColumn,
                root.pendingSlashCardIndex,
                root.pendingSlashReplaceStart,
                root.pendingSlashReplaceEnd,
                replacement)
            root.closeCardSlashMenu()
        }
        onCanceled: root.closeCardSlashMenu()
    }

    Menu {
        id: cardMenu
        MenuItem {
            text: qsTr("Delete Card")
            enabled: root.contextCardColumnIndex >= 0 && root.contextCardIndex >= 0
            onTriggered: root.removeCard(root.contextCardColumnIndex, root.contextCardIndex)
        }
    }

    Menu {
        id: columnMenu
        MenuItem {
            text: qsTr("Delete Group")
            enabled: root.contextColumnIndex >= 0 && root.boardColumns.length > 1
            onTriggered: root.removeColumn(root.contextColumnIndex)
        }
    }

    TextEdit {
        id: keyCatcher
        visible: false
        text: ""
    }

    property alias textControl: keyCatcher
}
