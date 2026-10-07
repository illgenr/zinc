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

    property var tableRows: []
    property bool updatingFromModel: false
    property string lastEmittedContent: ""
    readonly property int rowCount: tableRows.length
    readonly property int columnCount: rowCount > 0 ? tableRows[0].length : 0
    readonly property int minimumCellWidth: 120

    property int activeRow: 0
    property int activeColumn: 0
    property int selectionAnchorRow: 0
    property int selectionAnchorColumn: 0
    property int selectionFocusRow: 0
    property int selectionFocusColumn: 0
    readonly property int selectionTop: Math.min(selectionAnchorRow, selectionFocusRow)
    readonly property int selectionBottom: Math.max(selectionAnchorRow, selectionFocusRow)
    readonly property int selectionLeft: Math.min(selectionAnchorColumn, selectionFocusColumn)
    readonly property int selectionRight: Math.max(selectionAnchorColumn, selectionFocusColumn)

    property int editingRow: -1
    property int editingColumn: -1
    property string editOriginalText: ""
    property var textControl: keyCatcher

    function focusEntry(atEnd) {
        const row = atEnd ? rowCount - 1 : activeRow
        const column = atEnd ? columnCount - 1 : activeColumn
        return selectCell(row, column, false)
    }

    function applyInlineFormatState(result) {
        return false
    }

    function emptyRows(rows, columns) {
        const result = []
        for (let row = 0; row < rows; ++row) {
            const values = []
            for (let column = 0; column < columns; ++column) values.push("")
            result.push(values)
        }
        return result
    }

    function normalizeRows(rows) {
        if (!rows || rows.length < 1) return emptyRows(3, 3)
        let columns = 1
        for (let row = 0; row < rows.length; ++row) {
            if (Array.isArray(rows[row])) columns = Math.max(columns, rows[row].length)
        }
        return rows.map(row => {
            const source = Array.isArray(row) ? row : []
            const values = []
            for (let column = 0; column < columns; ++column) {
                const value = source[column]
                values.push((value === null || value === undefined) ? "" : String(value))
            }
            return values
        })
    }

    function loadFromContent() {
        if (content === lastEmittedContent) return
        updatingFromModel = true
        try {
            const object = JSON.parse(content || "")
            tableRows = normalizeRows(object && object.rows ? object.rows : null)
        } catch (error) {
            tableRows = emptyRows(3, 3)
        }
        clampSelection()
        updatingFromModel = false
    }

    function emitContent() {
        if (updatingFromModel) return
        const json = JSON.stringify({ rows: tableRows })
        if (json === content || json === lastEmittedContent) return
        lastEmittedContent = json
        contentEdited(json)
    }

    function cellText(row, column) {
        if (row < 0 || row >= rowCount || column < 0 || column >= columnCount) return ""
        return tableRows[row][column] || ""
    }

    function withCellValue(rows, row, column, value) {
        return rows.map((sourceRow, rowIndex) => {
            const nextRow = sourceRow.slice()
            if (rowIndex === row) nextRow[column] = value || ""
            return nextRow
        })
    }

    function setCellText(row, column, value) {
        if (row < 0 || row >= rowCount || column < 0 || column >= columnCount) return false
        const nextValue = value || ""
        if (cellText(row, column) === nextValue) return false
        tableRows = withCellValue(tableRows, row, column, nextValue)
        emitContent()
        return true
    }

    function clampRow(row) {
        return Math.max(0, Math.min(row, Math.max(0, rowCount - 1)))
    }

    function clampColumn(column) {
        return Math.max(0, Math.min(column, Math.max(0, columnCount - 1)))
    }

    function clampSelection() {
        activeRow = clampRow(activeRow)
        activeColumn = clampColumn(activeColumn)
        selectionAnchorRow = clampRow(selectionAnchorRow)
        selectionAnchorColumn = clampColumn(selectionAnchorColumn)
        selectionFocusRow = clampRow(selectionFocusRow)
        selectionFocusColumn = clampColumn(selectionFocusColumn)
    }

    function cellIndex(row, column) {
        return row * columnCount + column
    }

    function cellItem(row, column) {
        return cellsRepeater.itemAt(cellIndex(row, column))
    }

    function cellAtPosition(x, y) {
        if (rowCount < 1 || columnCount < 1) return null
        const columnWidth = tableGrid.width / columnCount
        const column = clampColumn(Math.floor(Math.max(0, Math.min(x, tableGrid.width - 1)) /
                                              Math.max(1, columnWidth)))
        const clampedY = Math.max(0, Math.min(y, tableGrid.implicitHeight - 1))
        for (let row = 0; row < rowCount; ++row) {
            const cell = cellItem(row, column)
            if (cell && clampedY >= cell.y && clampedY < cell.y + cell.height) {
                return { row: row, column: column }
            }
        }
        return { row: rowCount - 1, column: column }
    }

    function focusCell(row, column) {
        const cell = cellItem(row, column)
        if (!cell) return false
        textControl = cell.control
        cell.control.forceActiveFocus()
        ensureCellVisible(cell)
        return true
    }

    function ensureCellVisible(cell) {
        if (!cell || tableViewport.contentWidth <= tableViewport.width) return
        const left = cell.x
        const right = cell.x + cell.width
        if (left < tableViewport.contentX) {
            tableViewport.contentX = left
        } else if (right > tableViewport.contentX + tableViewport.width) {
            tableViewport.contentX = right - tableViewport.width
        }
    }

    function selectCell(row, column, extendSelection) {
        if (rowCount < 1 || columnCount < 1) return false
        const nextRow = clampRow(row)
        const nextColumn = clampColumn(column)
        activeRow = nextRow
        activeColumn = nextColumn
        selectionFocusRow = nextRow
        selectionFocusColumn = nextColumn
        if (!extendSelection) {
            selectionAnchorRow = nextRow
            selectionAnchorColumn = nextColumn
        }
        editingRow = -1
        editingColumn = -1
        Qt.callLater(() => root.focusCell(nextRow, nextColumn))
        blockFocused()
        return true
    }

    function moveSelection(rowDelta, columnDelta, extendSelection) {
        const nextRow = clampRow(activeRow + rowDelta)
        const nextColumn = clampColumn(activeColumn + columnDelta)
        if (nextRow === activeRow && nextColumn === activeColumn) return false
        return selectCell(nextRow, nextColumn, extendSelection)
    }

    function moveTab(reverse) {
        commitEdit()
        let position = cellIndex(activeRow, activeColumn) + (reverse ? -1 : 1)
        if (position < 0) return false
        if (position >= rowCount * columnCount) {
            addRow()
            position = (rowCount - 1) * columnCount
        }
        return selectCell(Math.floor(position / columnCount), position % columnCount, false)
    }

    function moveEnter(reverse) {
        commitEdit()
        let nextRow = activeRow + (reverse ? -1 : 1)
        if (nextRow < 0) return false
        if (nextRow >= rowCount) addRow()
        return selectCell(nextRow, activeColumn, false)
    }

    function selectAllCells() {
        if (rowCount < 1 || columnCount < 1) return false
        selectionAnchorRow = 0
        selectionAnchorColumn = 0
        selectionFocusRow = rowCount - 1
        selectionFocusColumn = columnCount - 1
        return true
    }

    function selectCurrentRow() {
        selectionAnchorRow = activeRow
        selectionFocusRow = activeRow
        selectionAnchorColumn = 0
        selectionFocusColumn = columnCount - 1
        return true
    }

    function selectCurrentColumn() {
        selectionAnchorRow = 0
        selectionFocusRow = rowCount - 1
        selectionAnchorColumn = activeColumn
        selectionFocusColumn = activeColumn
        return true
    }

    function isCellSelected(row, column) {
        return row >= selectionTop && row <= selectionBottom &&
               column >= selectionLeft && column <= selectionRight
    }

    function addRow() {
        const next = tableRows.map(row => row.slice())
        const row = []
        for (let column = 0; column < columnCount; ++column) row.push("")
        next.push(row)
        tableRows = next
        emitContent()
        return true
    }

    function removeLastRow() {
        if (rowCount <= 1) return false
        tableRows = tableRows.slice(0, rowCount - 1).map(row => row.slice())
        clampSelection()
        emitContent()
        return true
    }

    function addColumn() {
        tableRows = tableRows.map(row => {
            const next = row.slice()
            next.push("")
            return next
        })
        emitContent()
        return true
    }

    function removeLastColumn() {
        if (columnCount <= 1) return false
        tableRows = tableRows.map(row => row.slice(0, columnCount - 1))
        clampSelection()
        emitContent()
        return true
    }

    function clearSelectedCells() {
        tableRows = tableRows.map((row, rowIndex) => row.map((value, columnIndex) =>
            isCellSelected(rowIndex, columnIndex) ? "" : value))
        emitContent()
        return true
    }

    function beginEdit(row, column, replacement) {
        selectCell(row, column, false)
        editOriginalText = cellText(row, column)
        editingRow = row
        editingColumn = column
        if (replacement !== undefined) setCellText(row, column, replacement)
        Qt.callLater(() => {
            const cell = cellItem(row, column)
            if (!cell) return
            cell.control.forceActiveFocus()
            cell.control.cursorPosition = (cell.control.text || "").length
        })
        return true
    }

    function commitEdit() {
        if (editingRow < 0 || editingColumn < 0) return false
        editingRow = -1
        editingColumn = -1
        editOriginalText = ""
        return true
    }

    function cancelEdit() {
        if (editingRow < 0 || editingColumn < 0) return false
        const row = editingRow
        const column = editingColumn
        setCellText(row, column, editOriginalText)
        editingRow = -1
        editingColumn = -1
        editOriginalText = ""
        Qt.callLater(() => root.focusCell(row, column))
        return true
    }

    function moveToRowEdge(end, extendSelection) {
        return selectCell(activeRow, end ? columnCount - 1 : 0, extendSelection)
    }

    function moveToTableEdge(end, extendSelection) {
        return selectCell(end ? rowCount - 1 : 0,
                          end ? columnCount - 1 : 0,
                          extendSelection)
    }

    Component.onCompleted: loadFromContent()
    onContentChanged: loadFromContent()

    implicitHeight: tableLayout.implicitHeight
    onImplicitHeightChanged: {
        if (editor) editor.scheduleEnsureFocusedCursorVisible()
    }

    Column {
        id: tableLayout
        width: parent.width
        spacing: ThemeManager.spacingSmall

        Flickable {
            id: tableViewport
            objectName: "tableViewport"
            width: parent.width
            height: tableGrid.implicitHeight
            contentWidth: tableGrid.width
            contentHeight: tableGrid.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.HorizontalFlick
            clip: true

            ScrollBar.horizontal: ScrollBar {
                policy: tableViewport.contentWidth > tableViewport.width
                        ? ScrollBar.AsNeeded
                        : ScrollBar.AlwaysOff
            }

            GridLayout {
                id: tableGrid
                columns: Math.max(1, root.columnCount)
                columnSpacing: 0
                rowSpacing: 0
                width: Math.max(tableViewport.width, root.columnCount * root.minimumCellWidth)

                Repeater {
                    id: cellsRepeater
                    model: root.rowCount * root.columnCount

                    delegate: Rectangle {
                        id: cellFrame
                        objectName: "tableCell_" + cellRow + "_" + cellColumn
                        property int cellRow: Math.floor(index / Math.max(1, root.columnCount))
                        property int cellColumn: index % Math.max(1, root.columnCount)
                        property alias control: cellEdit
                        readonly property bool activeCell: root.activeRow === cellRow &&
                                                                   root.activeColumn === cellColumn
                        readonly property bool editing: root.editingRow === cellRow &&
                                                            root.editingColumn === cellColumn

                        Layout.fillWidth: true
                        Layout.minimumWidth: root.minimumCellWidth
                        Layout.preferredWidth: root.minimumCellWidth
                        implicitHeight: Math.max(cellEdit.contentHeight + ThemeManager.spacingSmall * 2, 36)
                        color: root.isCellSelected(cellRow, cellColumn)
                               ? ThemeManager.accentLight
                               : ThemeManager.background
                        border.width: activeCell ? 2 : 1
                        border.color: activeCell ? ThemeManager.accent : ThemeManager.border

                        TextEdit {
                            id: cellEdit
                            anchors.fill: parent
                            anchors.margins: ThemeManager.spacingSmall
                            text: root.cellText(cellFrame.cellRow, cellFrame.cellColumn)
                            color: ThemeManager.text
                            selectionColor: ThemeManager.accent
                            selectedTextColor: ThemeManager.text
                            font.family: ThemeManager.fontFamily
                            font.pixelSize: ThemeManager.fontSizeNormal
                            wrapMode: TextEdit.Wrap
                            readOnly: !cellFrame.editing
                            selectByMouse: cellFrame.editing
                            persistentSelection: true
                            Keys.priority: Keys.BeforeItem

                            onTextChanged: {
                                if (cellFrame.editing && text !== root.cellText(cellFrame.cellRow, cellFrame.cellColumn)) {
                                    root.setCellText(cellFrame.cellRow, cellFrame.cellColumn, text)
                                }
                            }

                            onActiveFocusChanged: {
                                if (activeFocus) root.blockFocused()
                            }

                            Keys.onPressed: function(event) {
                                const shift = !!(event.modifiers & Qt.ShiftModifier)
                                const control = !!(event.modifiers & Qt.ControlModifier)

                                if (cellFrame.editing) {
                                    if (event.key === Qt.Key_Escape) {
                                        event.accepted = root.cancelEdit()
                                    } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                                        event.accepted = true
                                        root.moveTab(event.key === Qt.Key_Backtab || shift)
                                    } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) &&
                                               !(event.modifiers & Qt.AltModifier)) {
                                        event.accepted = true
                                        root.moveEnter(shift)
                                    }
                                    return
                                }

                                if (control && event.key === Qt.Key_A) {
                                    event.accepted = root.selectAllCells()
                                } else if (control && event.key === Qt.Key_Space) {
                                    event.accepted = root.selectCurrentColumn()
                                } else if (shift && event.key === Qt.Key_Space) {
                                    event.accepted = root.selectCurrentRow()
                                } else if (event.key === Qt.Key_Left) {
                                    event.accepted = control
                                        ? root.selectCell(root.activeRow, 0, shift)
                                        : root.moveSelection(0, -1, shift)
                                } else if (event.key === Qt.Key_Right) {
                                    event.accepted = control
                                        ? root.selectCell(root.activeRow, root.columnCount - 1, shift)
                                        : root.moveSelection(0, 1, shift)
                                } else if (event.key === Qt.Key_Up) {
                                    event.accepted = control
                                        ? root.selectCell(0, root.activeColumn, shift)
                                        : root.moveSelection(-1, 0, shift)
                                } else if (event.key === Qt.Key_Down) {
                                    event.accepted = control
                                        ? root.selectCell(root.rowCount - 1, root.activeColumn, shift)
                                        : root.moveSelection(1, 0, shift)
                                } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                                    event.accepted = root.moveTab(event.key === Qt.Key_Backtab || shift)
                                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                                    event.accepted = root.moveEnter(shift)
                                } else if (event.key === Qt.Key_F2) {
                                    event.accepted = root.beginEdit(cellFrame.cellRow, cellFrame.cellColumn)
                                } else if (event.key === Qt.Key_Delete) {
                                    event.accepted = root.clearSelectedCells()
                                } else if (event.key === Qt.Key_Backspace) {
                                    root.clearSelectedCells()
                                    event.accepted = root.beginEdit(cellFrame.cellRow, cellFrame.cellColumn, "")
                                } else if (event.key === Qt.Key_Home) {
                                    event.accepted = control
                                            ? root.moveToTableEdge(false, shift)
                                            : root.moveToRowEdge(false, shift)
                                } else if (event.key === Qt.Key_End) {
                                    event.accepted = control
                                            ? root.moveToTableEdge(true, shift)
                                            : root.moveToRowEdge(true, shift)
                                } else if (event.text && event.text.length > 0 && !control &&
                                           !(event.modifiers & Qt.AltModifier)) {
                                    event.accepted = root.beginEdit(cellFrame.cellRow,
                                                                    cellFrame.cellColumn,
                                                                    event.text)
                                }
                                if (!event.accepted && root.editor && root.editor.handleEditorKeyEvent) {
                                    root.editor.handleEditorKeyEvent(event)
                                }
                            }
                        }

                        MouseArea {
                            id: cellMouse
                            anchors.fill: parent
                            enabled: !cellFrame.editing
                            acceptedButtons: Qt.LeftButton
                            property bool dragged: false

                            onPressed: function(mouse) {
                                dragged = false
                                const extend = !!(mouse.modifiers & Qt.ShiftModifier)
                                root.selectCell(cellFrame.cellRow, cellFrame.cellColumn, extend)
                            }

                            onPositionChanged: function(mouse) {
                                if (!pressed) return
                                const point = mapToItem(tableGrid, mouse.x, mouse.y)
                                const position = root.cellAtPosition(point.x, point.y)
                                if (!position || (position.row === root.activeRow &&
                                                  position.column === root.activeColumn)) return
                                dragged = true
                                root.selectCell(position.row, position.column, true)
                            }

                            onReleased: {
                                if (!dragged && (Qt.platform.os === "android" || Qt.platform.os === "ios")) {
                                    root.beginEdit(cellFrame.cellRow, cellFrame.cellColumn)
                                }
                            }

                            onDoubleClicked: root.beginEdit(cellFrame.cellRow, cellFrame.cellColumn)
                        }
                    }
                }
            }
        }

        Flow {
            width: parent.width
            spacing: ThemeManager.spacingSmall

            TableActionButton {
                objectName: "tableAddRowButton"
                text: "+ Row"
                onClicked: root.addRow()
            }
            TableActionButton {
                objectName: "tableAddColumnButton"
                text: "+ Column"
                onClicked: root.addColumn()
            }
            TableActionButton {
                text: "− Row"
                enabled: root.rowCount > 1
                onClicked: root.removeLastRow()
            }
            TableActionButton {
                text: "− Column"
                enabled: root.columnCount > 1
                onClicked: root.removeLastColumn()
            }
        }
    }

    component TableActionButton: Button {
        implicitHeight: 36
        contentItem: Text {
            text: parent.text
            color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
            font.family: ThemeManager.fontFamily
            font.pixelSize: ThemeManager.fontSizeSmall
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            color: parent.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusSmall
        }
    }

    TextEdit {
        id: keyCatcher
        visible: false
        text: ""
    }
}
