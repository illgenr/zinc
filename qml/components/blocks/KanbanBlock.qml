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
    property int contextColumnIndex: -1
    property string lastSerializedContent: ""
    property bool debugKanban: Qt.application.arguments.indexOf("--debug-kanban") !== -1 ||
                               Qt.application.arguments.indexOf("-debug-kanban") !== -1
    property double lastEditMs: 0

    property int dragFromColumn: -1
    property int dragFromCard: -1
    property int dragHoverColumn: -1
    property bool cardDropCommitted: false

    property int dragFromGroup: -1
    property int dragHoverGroup: -1
    property bool groupDropCommitted: false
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

    function debugLog() {
        if (!debugKanban) return
        const args = Array.prototype.slice.call(arguments)
        args.unshift("KANBAN:")
        console.log.apply(console, args)
    }

    function serializeBoard() {
        return JSON.stringify({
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
            boardColumns = normalized.columns
            wrapColumns = normalized.wrapColumns
        } catch (e) {
            const normalized = normalizeBoard(null)
            boardColumns = normalized.columns
            wrapColumns = normalized.wrapColumns
        }
        columnCount = boardColumns.length
        lastSerializedContent = serializeBoard()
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
        dragFromColumn = fromColumn
        dragFromCard = fromCard
        dragHoverColumn = fromColumn
        cardDropCommitted = false
        debugLog("beginCardDrag", "fromColumn=", fromColumn, "fromCard=", fromCard)
    }

    function commitCardDrop(toColumn, toCard) {
        if (cardDropCommitted) return
        if (dragFromColumn < 0 || dragFromCard < 0) return
        debugLog("commitCardDrop", "from=", dragFromColumn, dragFromCard, "to=", toColumn, toCard)
        moveCard(dragFromColumn, dragFromCard, toColumn, toCard)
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

            Text {
                text: "Kanban"
                color: ThemeManager.text
                font.family: ThemeManager.fontFamily
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Item { Layout.fillWidth: true }

            Button {
                text: "+ Column"
                onClicked: root.addColumn()
            }

            Button {
                text: root.wrapColumns ? "Wrap" : "Horizontal"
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
                                            target: null
                                            onActiveChanged: {
                                                if (active) {
                                                    root.beginGroupDrag(columnPanel.index)
                                                } else {
                                                    if (!root.groupDropCommitted && root.dragHoverGroup >= 0) {
                                                        root.commitGroupDrop(root.dragHoverGroup)
                                                    }
                                                    root.endGroupDrag()
                                                }
                                            }
                                        }
                                    }

                                    TextField {
                                        Layout.fillWidth: true
                                        text: ((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].title) || "")
                                        placeholderText: "Column"
                                        onTextEdited: root.updateColumnTitle(index, text)
                                        onActiveFocusChanged: {
                                            if (activeFocus) root.blockFocused()
                                        }
                                    }

                                    Button {
                                        text: "+ Card"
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
                                            model: ((root.boardColumns[columnPanel.index] && root.boardColumns[columnPanel.index].cards) || [])

                                            delegate: Rectangle {
                                                id: cardFrame
                                                required property int index
                                                required property var modelData
                                                readonly property int cardIndex: index
                                                property real dragStartX: 0
                                                property real dragStartY: 0

                                                width: cardsColumn.width
                                                implicitHeight: cardEditor.implicitHeight + dragBar.height + ThemeManager.spacingSmall * 2
                                                radius: ThemeManager.radiusSmall
                                                color: ThemeManager.surface
                                                border.width: 1
                                                border.color: ThemeManager.border
                                                z: cardDragHandler.active ? 100 : 0
                                                opacity: cardDragHandler.active ? 0.92 : 1.0

                                                Drag.active: cardDragHandler.active
                                                Drag.source: cardFrame
                                                Drag.hotSpot.x: width / 2
                                                Drag.hotSpot.y: dragBar.height / 2
                                                Drag.keys: ["kanban-card"]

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

            TapHandler {
                acceptedButtons: Qt.RightButton
                onTapped: function(eventPoint) {
                    boardMenu.x = eventPoint.position.x
                    boardMenu.y = eventPoint.position.y
                    boardMenu.open()
                }
            }
        }
    }

    Menu {
        id: boardMenu
        MenuItem {
            text: root.wrapColumns ? "Keep Adding Horizontally" : "Wrap Columns"
            onTriggered: root.setWrapColumns(!root.wrapColumns)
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
