import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Item {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1

    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal blockFocused()

    property bool updatingFromModel: false
    property var boardColumns: []
    property int columnCount: 0
    property bool wrapColumns: true
    property string boardName: "Kanban"
    property int contextColumnIndex: -1
    property string lastSerializedContent: ""
    property bool debugKanban: Qt.application.arguments.indexOf("--debug-kanban") !== -1 ||
                               Qt.application.arguments.indexOf("-debug-kanban") !== -1
    property double lastEditMs: 0

    property int dragFromColumn: -1
    property int dragFromCard: -1
    property int dragHoverColumn: -1
    property bool cardDropCommitted: false
    property bool dragFromSelectedGroup: false

    property int dragFromGroup: -1
    property int dragHoverGroup: -1
    property bool groupDropCommitted: false
    property var selectedCardKeys: ({})
    property bool preserveSelectionOnNextFocus: false
    property real columnWidthEstimate: Math.max(220,
                                                Math.min(root.width - ThemeManager.spacingLarge,
                                                         (root.width - ThemeManager.spacingSmall * 6) /
                                                         Math.max(1, Math.min(root.boardColumns.length, 3))))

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

    function focusCard(columnIndex, cardIndex) {
        const panel = columnRepeater.itemAt(columnIndex)
        if (!panel || !panel.cardRepeaterRef) return false
        const card = panel.cardRepeaterRef.itemAt(cardIndex)
        if (!card || !card.focusEditor) return false
        card.focusEditor()
        return true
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
            { title: "To Do", cards: ["Plan project"] },
            { title: "Doing", cards: [] },
            { title: "Done", cards: [] }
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
        cols.push({ title: "New", cards: [""] })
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
        dragFromSelectedGroup = selectedCardCount() > 1 && isCardSelected(fromColumn, fromCard)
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
        dragHoverGroup = -1
        dragFromColumn = -1
        dragFromCard = -1
    }

    function endCardDrag() {
        dragFromColumn = -1
        dragFromCard = -1
        dragHoverColumn = -1
        dragHoverGroup = -1
        dragFromSelectedGroup = false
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

    function updateCardHoverFromRootPoint(rootX, rootY, fallbackIndex) {
        const next = columnIndexAtRootPoint(rootX, rootY, fallbackIndex)
        if (next !== dragHoverColumn) {
            dragHoverColumn = next
            debugLog("cardHover resolved", "target=", next)
        }
        return next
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
                placeholderText: "Kanban"
                activeFocusOnTab: false
                onTextEdited: root.updateBoardName(text)
            }

            Item { Layout.fillWidth: true }

            Button {
                text: "+ Column"
                activeFocusOnTab: false
                onClicked: root.addColumn()
            }

            Button {
                text: root.wrapColumns ? "Wrap" : "Horizontal"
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
                                        Layout.fillWidth: true
                                        activeFocusOnTab: false
                                        text: ((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].title) || "")
                                        placeholderText: "Column"
                                        onTextEdited: root.updateColumnTitle(index, text)
                                        onActiveFocusChanged: {
                                            if (activeFocus) root.blockFocused()
                                        }
                                    }

                                    Button {
                                        text: "+ Card"
                                        activeFocusOnTab: false
                                        onClicked: root.addCard(index)
                                    }

                                    TapHandler {
                                        acceptedButtons: Qt.RightButton
                                        onTapped: function(eventPoint) {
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

                                    Rectangle {
                                        anchors.fill: parent
                                        radius: ThemeManager.radiusSmall
                                        color: "transparent"
                                        border.width: columnPanel.cardHover ? 2 : 0
                                        border.color: ThemeManager.accent
                                    }

                                    Column {
                                        id: cardsColumn
                                        width: parent.width
                                        spacing: ThemeManager.spacingSmall

                                        Repeater {
                                            Component.onCompleted: columnPanel.cardRepeaterRef = this
                                            model: ((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].cards) || [])

                                            delegate: Rectangle {
                                                id: cardFrame
                                                required property int index
                                                required property var modelData
                                                readonly property int cardIndex: index
                                                readonly property bool selected: root.isCardSelected(columnPanel.index, cardIndex)
                                                property real dragStartX: 0
                                                property real dragStartY: 0
                                                function focusEditor() {
                                                    cardEditor.forceActiveFocus()
                                                }

                                                width: cardsColumn.width
                                                implicitHeight: cardEditor.implicitHeight + dragBar.height + ThemeManager.spacingSmall * 2
                                                radius: ThemeManager.radiusSmall
                                                color: ThemeManager.surface
                                                border.width: selected ? 2 : 1
                                                border.color: selected ? ThemeManager.accent : ThemeManager.border
                                                z: cardDragHandler.active ? 100 : 0
                                                opacity: cardDragHandler.active ? 0.92 : 1.0

                                                Drag.active: cardDragHandler.active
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
                                                    }
                                                }

                                                Rectangle {
                                                    id: dragBar
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.top: parent.top
                                                    height: 18
                                                    radius: ThemeManager.radiusSmall
                                                    color: cardDragHandler.active ? ThemeManager.accentLight : ThemeManager.surfaceHover

                                                    Text {
                                                        anchors.centerIn: parent
                                                        text: "drag"
                                                        color: ThemeManager.textMuted
                                                        font.pixelSize: ThemeManager.fontSizeSmall
                                                    }

                                                    DragHandler {
                                                        id: cardDragHandler
                                                        target: cardFrame
                                                        onActiveChanged: {
                                                            if (active) {
                                                                cardFrame.dragStartX = cardFrame.x
                                                                cardFrame.dragStartY = cardFrame.y
                                                                root.beginCardDrag(columnPanel.index, cardFrame.cardIndex)
                                                                const pressPosInRoot = dragBar.mapToItem(root,
                                                                    cardDragHandler.centroid.pressPosition.x,
                                                                    cardDragHandler.centroid.pressPosition.y)
                                                                root.updateCardHoverFromRootPoint(
                                                                    pressPosInRoot.x,
                                                                    pressPosInRoot.y,
                                                                    columnPanel.index)
                                                            } else {
                                                                const releasePosInRoot = dragBar.mapToItem(root,
                                                                    cardDragHandler.centroid.position.x,
                                                                    cardDragHandler.centroid.position.y)
                                                                const resolvedTarget = root.updateCardHoverFromRootPoint(
                                                                    releasePosInRoot.x,
                                                                    releasePosInRoot.y,
                                                                    columnPanel.index)
                                                                root.debugLog("cardDrag release",
                                                                    "x=", Math.round(releasePosInRoot.x),
                                                                    "y=", Math.round(releasePosInRoot.y),
                                                                    "hover=", root.dragHoverColumn,
                                                                    "resolved=", resolvedTarget)
                                                                if (!root.cardDropCommitted && resolvedTarget >= 0) {
                                                                    root.commitCardDrop(resolvedTarget, -1)
                                                                }
                                                                cardFrame.x = cardFrame.dragStartX
                                                                cardFrame.y = cardFrame.dragStartY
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
                                                                columnPanel.index)
                                                        }
                                                    }

                                                    TapHandler {
                                                        acceptedButtons: Qt.LeftButton
                                                        onTapped: function(eventPoint) {
                                                            const additive = !!(eventPoint.modifiers & Qt.ControlModifier) ||
                                                                             !!(eventPoint.modifiers & Qt.MetaModifier)
                                                            root.selectCard(columnPanel.index, cardFrame.cardIndex, additive)
                                                            root.preserveSelectionOnNextFocus = additive
                                                            cardEditor.forceActiveFocus()
                                                        }
                                                    }
                                                }

                                                TextEdit {
                                                    id: cardEditor
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.top: dragBar.bottom
                                                    anchors.margins: ThemeManager.spacingSmall

                                                    text: cardFrame.modelData || ""
                                                    color: ThemeManager.text
                                                    font.family: ThemeManager.fontFamily
                                                    font.pixelSize: ThemeManager.fontSizeNormal
                                                    wrapMode: TextEdit.Wrap
                                                    selectByMouse: true
                                                    persistentSelection: true

                                                    onTextChanged: {
                                                        if (!activeFocus) return
                                                        root.updateCardText(columnPanel.index, cardFrame.cardIndex, text)
                                                    }

                                                    onActiveFocusChanged: {
                                                        if (activeFocus) {
                                                            if (root.preserveSelectionOnNextFocus) {
                                                                root.preserveSelectionOnNextFocus = false
                                                            } else {
                                                                root.selectCard(columnPanel.index, cardFrame.cardIndex, false)
                                                            }
                                                            root.blockFocused()
                                                        }
                                                    }

                                                    Keys.onReturnPressed: function(event) {
                                                        if (event.modifiers & Qt.ShiftModifier) {
                                                            event.accepted = false
                                                        } else {
                                                            event.accepted = true
                                                            root.enterPressed()
                                                        }
                                                    }

                                                    Keys.onPressed: function(event) {
                                                        const ctrl = !!(event.modifiers & Qt.ControlModifier) || !!(event.modifiers & Qt.MetaModifier)
                                                        if (ctrl && (event.key === Qt.Key_Left || event.key === Qt.Key_Right)) {
                                                            const direction = event.key === Qt.Key_Left ? -1 : 1
                                                            event.accepted = true
                                                            const next = root.moveCardToAdjacentColumn(columnPanel.index, cardFrame.cardIndex, direction)
                                                            if (next.columnIndex >= 0 && next.cardIndex >= 0) {
                                                                Qt.callLater(function() {
                                                                    root.focusCard(next.columnIndex, next.cardIndex)
                                                                })
                                                            }
                                                            return
                                                        }
                                                        if (event.key === Qt.Key_Tab && !(event.modifiers & Qt.ControlModifier) && !(event.modifiers & Qt.AltModifier)) {
                                                            const reverse = !!(event.modifiers & Qt.ShiftModifier)
                                                            const next = root.nextCardPosition(columnPanel.index, cardFrame.cardIndex, reverse)
                                                            event.accepted = true
                                                            if (next.columnIndex >= 0 && next.cardIndex >= 0) {
                                                                Qt.callLater(function() {
                                                                    root.selectCard(next.columnIndex, next.cardIndex, false)
                                                                    root.focusCard(next.columnIndex, next.cardIndex)
                                                                })
                                                            }
                                                            return
                                                        }
                                                        if (event.key === Qt.Key_Backspace &&
                                                            text.length === 0 &&
                                                            (((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].cards) || []).length === 1) &&
                                                            root.boardColumns.length === 1) {
                                                            event.accepted = true
                                                            root.backspaceOnEmpty()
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
    }

    Menu {
        id: columnMenu
        MenuItem {
            text: "Delete Group"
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
