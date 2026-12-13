import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "TableFormula.js" as Formula
import "ImeGuard.js" as ImeGuard

FocusScope {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1

    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal blockFocused()

    property var columnWidths: []
    property var rowHeights: []
    property string pageId: editor ? editor.pageId : ""
    readonly property string headerMode: EditorPreferences.tableHeaderMode(pageId)
    readonly property int headerSize: frozenRowCount > 0 || headerMode === "always" ||
        (headerMode === "focus" && (activeFocus || designatorsMenu.visible)) ? 32 : 0
    property var tableRows: []
    property var cellFormats: ({})
    property var cellBorderMasks: ({})
    // Top, bottom, left and right are independent bits; old tables retain their grid.
    readonly property var borderSides: [
        { key: "Top", label: QT_TR_NOOP("Top border"), bit: 1, opposite: 2, row: -1, column: 0 },
        { key: "Bottom", label: QT_TR_NOOP("Bottom border"), bit: 2, opposite: 1, row: 1, column: 0 },
        { key: "Left", label: QT_TR_NOOP("Left border"), bit: 4, opposite: 8, row: 0, column: -1 },
        { key: "Right", label: QT_TR_NOOP("Right border"), bit: 8, opposite: 4, row: 0, column: 1 }
    ]

    function cellBorders(row, column) {
        const mask = cellBorderMasks[row + ":" + column]
        return mask === undefined ? 15 : mask
    }

    function selectionHasBorder(bit) {
        for (let row = selectionTop; row <= selectionBottom; ++row) {
            for (let column = selectionLeft; column <= selectionRight; ++column) {
                if (!(cellBorders(row, column) & bit)) return false
            }
        }
        return true
    }

    function setSelectedBorders(mask) { return applySelectedBorders(mask, 15) }

    function applySelectedBorders(mask, sides) {
        const next = Object.assign({}, cellBorderMasks)
        function setSide(row, column, bit, enabled) {
            if (row < 0 || row >= rowCount || column < 0 || column >= columnCount) return
            const key = row + ":" + column
            const previous = next[key] === undefined ? 15 : next[key]
            next[key] = enabled ? previous | bit : previous & ~bit
        }
        for (let row = selectionTop; row <= selectionBottom; ++row) {
            for (let column = selectionLeft; column <= selectionRight; ++column) {
                for (const side of borderSides) {
                    if (!(sides & side.bit)) continue
                    const enabled = !!(mask & side.bit)
                    setSide(row, column, side.bit, enabled)
                    setSide(row + side.row, column + side.column, side.opposite, enabled)
                }
            }
        }
        cellBorderMasks = next
        emitContent()
        return true
    }

    function toggleSelectedBorder(bit) {
        return applySelectedBorders(selectionHasBorder(bit) ? 0 : bit, bit)
    }

    function openCellContextMenu(row, column, x, y) {
        if (editingRow === row && editingColumn === column && editor) {
            const control = cellItem(row, column).control
            const point = root.mapToItem(control, x, y)
            return editor.openTextContextMenuForBlock(blockIndex, control, point.x, point.y)
        }
        commitEdit()
        if (!isCellSelected(row, column)) selectCell(row, column, false)
        root.focusCell(root.activeRow, root.activeColumn)
        designatorsMenu.popup(x, y)
        return true
    }
    property var cellTypingAttrs: ({})
    property int frozenRowCount: 0
    readonly property bool canFreezeSelection: selectionTop === 0 && selectionLeft === 0 && selectionRight === columnCount - 1
    property bool resizing: false
    property bool dimensionChangePending: false
    readonly property bool suppressCursorReveal: resizing || dimensionChangePending
    readonly property real frozenHeight: {
        const last = frozenRowCount > 0 ? cellItem(Math.min(frozenRowCount, rowCount) - 1, 0) : null
        return last ? headerSize + last.y + last.height : 0
    }

    function finishDimensionChange() { dimensionChangePending = false }
    function beginDimensionChange() {
        dimensionChangePending = true
        Qt.callLater(root.finishDimensionChange)
    }
    readonly property var inlineRuns: cellRuns(activeRow, activeColumn)
    property var typingAttrs: ({})
    readonly property real frozenOffset: {
        if (frozenRowCount === 0 || !editor || !editor.tableScrollViewport) return 0
        const viewport = editor.tableScrollViewport
        const scrollY = viewport.contentY
        const top = tableViewport.mapToItem(viewport.contentItem, 0, 0).y
        return Math.max(0, Math.min(scrollY - top, tableViewport.height - frozenHeight))
    }

    function cellRuns(row, column) { return cellFormats[row + ":" + column] || [] }

    function filterCellData(data, keep) {
        const next = {}
        for (const key of Object.keys(data)) {
            const position = key.split(":").map(Number)
            if (keep(position[0], position[1])) next[key] = data[key]
        }
        return next
    }

    function formatCells(format) {
        const next = Object.assign({}, cellFormats)
        const nextTyping = Object.assign({}, cellTypingAttrs)
        for (let row = selectionTop; row <= selectionBottom; ++row) {
            for (let column = selectionLeft; column <= selectionRight; ++column) {
                const cell = cellItem(row, column)
                const text = cell.editing ? cellText(row, column) : displayText(row, column)
                const start = cell.editing ? cell.control.selectionStart : 0
                const end = cell.editing ? cell.control.selectionEnd : text.length
                const result = InlineRichText.applyFormat(text, cellRuns(row, column), start, end,
                                                          cell.control.cursorPosition, format, typingAttrs)
                next[row + ":" + column] = result.runs
                if (cell.editing || text.length === 0) {
                    nextTyping[row + ":" + column] = result.typingAttrs || ({})
                    if (cell.editing) typingAttrs = result.typingAttrs || ({})
                }
            }
        }
        cellFormats = next
        cellTypingAttrs = nextTyping
        emitContent()
        return true
    }

    function selectHeader(row, column, extend) {
        commitEdit()
        selectCell(row >= 0 ? row : activeRow, column >= 0 ? column : activeColumn, !!extend)
        if (row >= 0) {
            selectionAnchorColumn = 0
            selectionFocusColumn = columnCount - 1
        } else {
            selectionAnchorRow = 0
            selectionFocusRow = rowCount - 1
        }
        return true
    }

    function displayText(row, column) { return Formula.display(tableRows, row, column) }
    function columnWidth(column) {
        return columnWidths[column] || Math.max(minimumCellWidth, (width - headerSize) / Math.max(1, columnCount))
    }
    function rowHeight(row) { return rowHeights[row] || 36 }
    function resizeColumn(column, size) {
        beginDimensionChange()
        const next = columnWidths.slice()
        next[column] = Math.max(60, size)
        columnWidths = next
        emitContent()
    }
    function measureCell(row, column, wrapped) {
        const cell = cellItem(row, column)
        cellMeasure.font = cell.control.font
        cellMeasure.width = Math.max(1, columnWidth(column) - ThemeManager.spacingSmall * 2)
        cellMeasure.wrapMode = wrapped ? TextEdit.Wrap : TextEdit.NoWrap
        cellMeasure.text = cell.control.text
        cellMeasure.runs = cellRuns(row, column)
        measureHighlighter.applyNow()
        return { width: cellMeasure.contentWidth, height: cellMeasure.contentHeight }
    }

    function autoSizeColumn(column) {
        const widths = Array.from({length: rowCount}, (_, row) => measureCell(row, column, false).width)
        resizeColumn(column, Math.ceil(Math.max(0, ...widths)) + ThemeManager.spacingSmall * 2)
    }

    function autoSizeRow(row) {
        const heights = Array.from({length: columnCount}, (_, column) => measureCell(row, column, true).height)
        resizeRow(row, Math.ceil(Math.max(0, ...heights)) + ThemeManager.spacingSmall * 2)
    }

    function insertCellNewline(row, column) {
        const editing = editingRow === row && editingColumn === column
        if (!editing) beginEdit(row, column)
        const insert = () => {
            const control = cellItem(row, column).control
            const position = control.selectionStart
            control.remove(position, control.selectionEnd)
            control.insert(position, "\n")
            control.cursorPosition = position + 1
        }
        if (editing) insert()
        else Qt.callLater(insert)
        return true
    }

    function resizeRow(row, size) {
        beginDimensionChange()
        const next = rowHeights.slice()
        next[row] = Math.max(36, size)
        rowHeights = next
        emitContent()
    }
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
    property var editOriginalRuns: []
    property var textControl: keyCatcher

    readonly property bool formulaEditing: editingRow >= 0 && editingColumn >= 0 &&
        cellText(editingRow, editingColumn).trim().startsWith("=")
    property int referenceStart: -1
    property int referenceLength: 0
    property int referenceAnchorRow: 0
    property int referenceAnchorColumn: 0
    property int referenceRow: 0
    property int referenceColumn: 0
    property bool insertingReference: false
    readonly property var cursorRevealControl: referenceStart >= 0 && cellItem(referenceRow, referenceColumn)
        ? cellItem(referenceRow, referenceColumn).control : textControl

    function openDesignatorsMenu(x, y) {
        designatorsMenu.popup(x, y)
    }

    function resetReference() {
        referenceStart = -1
        referenceLength = 0
    }

    function expectsReference() {
        if (!formulaEditing) return false
        if (referenceStart >= 0) return true
        const control = cellItem(editingRow, editingColumn).control
        return /[=(,+\-*/^]\s*$/.test(control.text.slice(0, control.cursorPosition))
    }

    function pickReference(row, column, extend, append) {
        if (!formulaEditing) return false
        const control = cellItem(editingRow, editingColumn).control
        const hadReference = referenceStart >= 0
        append = append && hadReference
        insertingReference = true
        let source = control.text
        if (!hadReference || append) {
            let position = append && hadReference ? referenceStart + referenceLength : control.selectionStart
            let length = append ? 0 : control.selectionEnd - control.selectionStart
            // Empty function parentheses are a convenient mouse reference target.
            if (!hadReference && position === source.length && /\(\s*\)$/.test(source)) {
                position = source.lastIndexOf(")")
            }
            if (append) {
                source = source.slice(0, position) + "," + source.slice(position)
                ++position
            }
            referenceStart = position
            referenceLength = length
        }
        if (!extend || !hadReference || append) {
            referenceAnchorRow = row
            referenceAnchorColumn = column
        }
        referenceRow = row
        referenceColumn = column
        const top = Math.min(referenceAnchorRow, row)
        const bottom = Math.max(referenceAnchorRow, row)
        const left = Math.min(referenceAnchorColumn, column)
        const right = Math.max(referenceAnchorColumn, column)
        const first = Formula.columnLabel(left) + (top + 1)
        const last = Formula.columnLabel(right) + (bottom + 1)
        const reference = first === last ? first : first + ":" + last
        const next = source.slice(0, referenceStart) + reference + source.slice(referenceStart + referenceLength)
        referenceLength = reference.length
        setCellText(editingRow, editingColumn, next)
        control.cursorPosition = referenceStart + referenceLength
        control.forceActiveFocus()
        insertingReference = false
        ensureCellVisible(cellItem(row, column))
        if (editor) editor.scheduleEnsureFocusedCursorVisible()
        return true
    }

    function pageRow(row, direction) {
        const viewHeight = editor ? editor.tableNavigationHeight : (parent ? parent.height : 360)
        const distance = Math.max(48, viewHeight * 0.85)
        const origin = cellItem(row, activeColumn)
        let target = row
        if (!origin) return row
        do {
            const next = clampRow(target + direction)
            if (next === target) break
            target = next
        } while (Math.abs(cellItem(target, activeColumn).y - origin.y) < distance)
        return target
    }

    function movePage(direction, extend) {
        commitEdit()
        selectCell(pageRow(activeRow, direction), activeColumn, extend)
        return true
    }

    function focusEntry(atEnd) {
        const row = atEnd ? rowCount - 1 : activeRow
        const column = atEnd ? columnCount - 1 : activeColumn
        return selectCell(row, column, false)
    }

    function applyInlineFormatState(result) {
        if (!result) return false
        if (result.tableFormat) return formatCells(result.tableFormat)
        const next = Object.assign({}, cellFormats)
        next[activeRow + ":" + activeColumn] = result.runs || []
        cellFormats = next
        typingAttrs = result.typingAttrs || ({})
        cellTypingAttrs = Object.assign({}, cellTypingAttrs, { [activeRow + ":" + activeColumn]: typingAttrs })
        if (editingRow >= 0 && "text" in result) setCellText(activeRow, activeColumn, result.text)
        emitContent()
        return true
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
            cellFormats = object.cellFormats || ({})
            cellBorderMasks = object.cellBorderMasks || ({})
            cellTypingAttrs = object.cellTypingAttrs || ({})
            frozenRowCount = Math.max(0, Math.min(rowCount,
                Number.isInteger(object.frozenRowCount) ? object.frozenRowCount : (object.freezeFirstRow === true ? 1 : 0)))
            columnWidths = Array.isArray(object.columnWidths) ? object.columnWidths.map(v => Number.isFinite(v) && v >= 60 ? v : 0) : []
            rowHeights = Array.isArray(object.rowHeights) ? object.rowHeights.map(v => Number.isFinite(v) && v >= 36 ? v : 0) : []
        } catch (error) {
            tableRows = emptyRows(3, 3)
            cellFormats = ({})
            cellBorderMasks = ({})
            cellTypingAttrs = ({})
            frozenRowCount = 0
            columnWidths = []
            rowHeights = []
        }
        clampSelection()
        updatingFromModel = false
    }

    function emitContent() {
        if (updatingFromModel) return
        const json = JSON.stringify({ rows: tableRows, columnWidths: columnWidths, rowHeights: rowHeights, cellFormats: cellFormats, cellBorderMasks: cellBorderMasks, cellTypingAttrs: cellTypingAttrs, frozenRowCount: frozenRowCount })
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
        const reconciled = InlineRichText.reconcileTextChange(cellText(row, column), nextValue,
                                                               cellRuns(row, column), cellTypingAttrs[row + ":" + column] || typingAttrs, nextValue.length)
        const formats = Object.assign({}, cellFormats)
        formats[row + ":" + column] = reconciled.runs || []
        cellFormats = formats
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
        let column = columnCount - 1
        let edge = 0
        for (let c = 0; c < columnCount; ++c) {
            edge += root.columnWidth(c)
            if (x < edge) { column = c; break }
        }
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
        const left = cell.x + tableGrid.x
        const right = left + cell.width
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
        typingAttrs = cellTypingAttrs[nextRow + ":" + nextColumn] || ({})
        selectionFocusRow = nextRow
        selectionFocusColumn = nextColumn
        if (!extendSelection) {
            selectionAnchorRow = nextRow
            selectionAnchorColumn = nextColumn
        }
        resetReference()
        editingRow = -1
        editingColumn = -1
        blockFocused()
        if (!root.focusCell(nextRow, nextColumn)) {
            Qt.callLater(() => root.focusCell(nextRow, nextColumn))
        }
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
        if (referenceStart >= 0) {
            return row >= Math.min(referenceAnchorRow, referenceRow) &&
                   row <= Math.max(referenceAnchorRow, referenceRow) &&
                   column >= Math.min(referenceAnchorColumn, referenceColumn) &&
                   column <= Math.max(referenceAnchorColumn, referenceColumn)
        }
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
        cellBorderMasks = filterCellData(cellBorderMasks, (row, column) => row < rowCount - 1)
        cellFormats = filterCellData(cellFormats, (row, column) => row < rowCount - 1)
        cellTypingAttrs = filterCellData(cellTypingAttrs, (row, column) => row < rowCount - 1)
        frozenRowCount = Math.min(frozenRowCount, rowCount - 1)
        rowHeights = rowHeights.slice(0, rowCount - 1)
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
        cellBorderMasks = filterCellData(cellBorderMasks, (row, column) => column < columnCount - 1)
        cellFormats = filterCellData(cellFormats, (row, column) => column < columnCount - 1)
        cellTypingAttrs = filterCellData(cellTypingAttrs, (row, column) => column < columnCount - 1)
        columnWidths = columnWidths.slice(0, columnCount - 1)
        tableRows = tableRows.map(row => row.slice(0, columnCount - 1))
        clampSelection()
        emitContent()
        return true
    }

    function clearSelectedCells() {
        cellFormats = filterCellData(cellFormats, (row, column) => !isCellSelected(row, column))
        tableRows = tableRows.map((row, rowIndex) => row.map((value, columnIndex) =>
            isCellSelected(rowIndex, columnIndex) ? "" : value))
        emitContent()
        return true
    }

    function copySelectedCellsToClipboard() {
        if (!Clipboard.setTableCells) return false
        const rows = []
        for (let row = selectionTop; row <= selectionBottom; ++row) {
            const values = []
            for (let column = selectionLeft; column <= selectionRight; ++column) {
                values.push(cellText(row, column))
            }
            rows.push(values)
        }
        Clipboard.setTableCells(rows)
        return true
    }

    function cutSelectedCellsToClipboard() {
        if (!copySelectedCellsToClipboard()) return false
        return clearSelectedCells()
    }

    function pasteIntoCells() {
        if (Clipboard.blocksMarkdown && Clipboard.blocksMarkdown().length > 0 &&
            root.editor && root.editor.pasteFromClipboard) {
            return root.editor.pasteFromClipboard(root.blockIndex)
        }
        const pasted = Clipboard.tableRowsForCellPaste ? Clipboard.tableRowsForCellPaste() : []
        if (!pasted || pasted.length === 0) return false

        const pastedHeight = pasted.length
        let pastedWidth = 1
        for (let r = 0; r < pastedHeight; ++r) {
            const row = pasted[r]
            if (row && row.length > pastedWidth) pastedWidth = row.length
        }

        if (pastedHeight === 1 && pastedWidth === 1 &&
            (selectionTop !== selectionBottom || selectionLeft !== selectionRight)) {
            const fillValue = pasted[0] && pasted[0].length > 0 ? String(pasted[0][0] || "") : ""
            tableRows = tableRows.map((row, rowIndex) => row.map((value, columnIndex) =>
                isCellSelected(rowIndex, columnIndex) ? fillValue : value))
            emitContent()
            return true
        }

        const startRow = selectionTop
        const startCol = selectionLeft
        const nextRowCount = Math.max(rowCount, startRow + pastedHeight)
        const nextColCount = Math.max(columnCount, startCol + pastedWidth)
        const nextRows = []
        for (let r = 0; r < nextRowCount; ++r) {
            const row = []
            const existing = r < rowCount ? tableRows[r] : null
            for (let c = 0; c < nextColCount; ++c) {
                row.push(existing && c < existing.length ? existing[c] : "")
            }
            nextRows.push(row)
        }
        for (let r = 0; r < pastedHeight; ++r) {
            const sourceRow = pasted[r] || []
            for (let c = 0; c < pastedWidth; ++c) {
                const value = c < sourceRow.length && sourceRow[c] !== null && sourceRow[c] !== undefined
                    ? String(sourceRow[c])
                    : ""
                nextRows[startRow + r][startCol + c] = value
            }
        }
        tableRows = nextRows
        activeRow = startRow
        activeColumn = startCol
        selectionAnchorRow = startRow
        selectionAnchorColumn = startCol
        selectionFocusRow = startRow + pastedHeight - 1
        selectionFocusColumn = startCol + pastedWidth - 1
        emitContent()
        return true
    }

    function beginEdit(row, column, replacement) {
        selectCell(row, column, false)
        editOriginalText = cellText(row, column)
        editOriginalRuns = cellRuns(row, column)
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
        resetReference()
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
        cellFormats = Object.assign({}, cellFormats, { [row + ":" + column]: editOriginalRuns })
        emitContent()
        resetReference()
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
        if (editor && !suppressCursorReveal) editor.scheduleEnsureFocusedCursorVisible()
    }

    Keys.onPressed: function(event) {
        if (root.editingRow >= 0) return
        const control = !!(event.modifiers & (Qt.ControlModifier | Qt.MetaModifier))
        const crossBlock = !!(root.editor && root.editor.hasCrossBlockSelection)
        if ((event.matches(StandardKey.Cut) || (control && event.key === Qt.Key_X)) && !crossBlock) {
            event.accepted = root.cutSelectedCellsToClipboard()
        } else if ((event.matches(StandardKey.Copy) || (control && event.key === Qt.Key_C)) && !crossBlock) {
            event.accepted = root.copySelectedCellsToClipboard()
        } else if (event.matches(StandardKey.Paste) || (control && event.key === Qt.Key_V)) {
            event.accepted = root.pasteIntoCells()
        } else if (event.key === Qt.Key_Delete) {
            event.accepted = root.clearSelectedCells()
        } else if (control && event.key === Qt.Key_A) {
            event.accepted = root.selectAllCells()
        }
    }

    Column {
        id: tableLayout
        width: parent.width
        spacing: ThemeManager.spacingSmall

        Flickable {
            id: tableViewport
            objectName: "tableViewport"
            width: parent.width
            height: tableGrid.implicitHeight + root.headerSize
            contentWidth: tableGrid.width + root.headerSize
            contentHeight: tableGrid.implicitHeight + root.headerSize
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.HorizontalFlick
            clip: true

            ScrollBar.horizontal: ScrollBar {
                policy: tableViewport.contentWidth > tableViewport.width
                        ? ScrollBar.AsNeeded
                        : ScrollBar.AlwaysOff
            }

            MouseArea {
                anchors.fill: parent
                z: 20
                enabled: PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
                acceptedButtons: Qt.RightButton
                cursorShape: undefined
                onClicked: function(mouse) {
                    const point = mapToItem(root, mouse.x, mouse.y)
                    const gridPoint = mapToItem(tableGrid, mouse.x, mouse.y)
                    if (root.frozenRowCount > 0 && gridPoint.y >= root.frozenOffset && gridPoint.y < root.frozenOffset + root.frozenHeight - root.headerSize)
                        gridPoint.y -= root.frozenOffset
                    const cell = root.cellAtPosition(gridPoint.x, gridPoint.y)
                    if (cell) root.openCellContextMenu(cell.row, cell.column, point.x, point.y)
                }
            }

            Row {
                id: columnHeaders
                x: root.headerSize
                y: root.frozenOffset
                z: 3
                visible: root.headerSize > 0
                Repeater {
                    model: root.columnCount
                    Rectangle {
                        id: columnHeader
                        readonly property int columnIndex: index
                        objectName: "tableColumnHeader_" + index
                        width: root.columnWidth(index); height: root.headerSize
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: undefined
                            onClicked: function(mouse) { root.selectHeader(-1, index, !!(mouse.modifiers & Qt.ShiftModifier)) }
                        }
                        color: ThemeManager.surface
                        border.color: ThemeManager.border
                        Text {
                            anchors.centerIn: parent
                            text: Formula.columnLabel(index)
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                        }
                        ResizeArea {
                            objectName: "tableColumnHeaderResize_" + columnHeader.columnIndex
                            x: parent.width - width / 2
                            width: 12; height: parent.height
                            horizontal: true
                            initialSize: root.columnWidth(columnHeader.columnIndex)
                            onResize: function(delta) { root.resizeColumn(columnHeader.columnIndex, startSize + delta) }
                            onDoubleClicked: root.autoSizeColumn(columnHeader.columnIndex)
                        }
                    }
                }
            }

            GridLayout {
                id: tableGrid
                x: root.headerSize
                y: root.headerSize
                columns: Math.max(1, root.columnCount)
                columnSpacing: 0
                rowSpacing: 0
                width: Array.from({length: root.columnCount}, (_, c) => root.columnWidth(c)).reduce((a, b) => a + b, 0)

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

                        z: cellRow < root.frozenRowCount ? 2 : 0
                        transform: Translate { y: cellFrame.cellRow < root.frozenRowCount ? root.frozenOffset : 0 }

                        Layout.minimumWidth: root.columnWidth(cellColumn)
                        Layout.maximumWidth: root.columnWidth(cellColumn)
                        Layout.preferredWidth: root.columnWidth(cellColumn)
                        Layout.fillHeight: true
                        implicitHeight: Math.max(cellEdit.contentHeight + ThemeManager.spacingSmall * 2, root.rowHeight(cellRow))
                        color: root.isCellSelected(cellRow, cellColumn)
                               ? Qt.tint(ThemeManager.background, ThemeManager.accentLight)
                               : ThemeManager.background
                        readonly property int borderMask: root.cellBorders(cellRow, cellColumn)
                        Repeater {
                            model: root.borderSides
                            delegate: Rectangle {
                                required property var modelData
                                objectName: "tableBorder_" + modelData.key
                                visible: !!(cellFrame.borderMask & modelData.bit)
                                color: ThemeManager.border
                                x: modelData.bit === 8 ? cellFrame.width - 1 : 0
                                y: modelData.bit === 2 ? cellFrame.height - 1 : 0
                                width: modelData.bit <= 2 ? cellFrame.width : 1
                                height: modelData.bit <= 2 ? 1 : cellFrame.height
                            }
                        }
                        Rectangle {
                            anchors.fill: parent
                            color: "transparent"
                            border.width: 2
                            border.color: ThemeManager.accent
                            visible: cellFrame.activeCell
                        }

                        TextEdit {
                            id: cellEdit
                            anchors.fill: parent
                            anchors.margins: ThemeManager.spacingSmall
                            text: cellFrame.editing ? root.cellText(cellFrame.cellRow, cellFrame.cellColumn)
                                                    : root.displayText(cellFrame.cellRow, cellFrame.cellColumn)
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

                            SpellCheckHighlighter {
                                document: cellEdit.textDocument
                                runs: root.cellRuns(cellFrame.cellRow, cellFrame.cellColumn)
                                spellCheckEnabled: GeneralPreferences.spellCheckEnabled
                                    && PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
                                    && !root.cellText(cellFrame.cellRow, cellFrame.cellColumn).trim().startsWith("=")
                            }

                            onTextChanged: {
                                if (cellFrame.editing && text !== root.cellText(cellFrame.cellRow, cellFrame.cellColumn)) {
                                    if (!root.insertingReference) root.resetReference()
                                    root.setCellText(cellFrame.cellRow, cellFrame.cellColumn, text)
                                }
                            }

                            onCursorPositionChanged: {
                                if (!root.insertingReference && cellFrame.editing && root.referenceStart >= 0 &&
                                    cursorPosition !== root.referenceStart + root.referenceLength) root.resetReference()
                            }

                            onActiveFocusChanged: {
                                if (activeFocus) root.blockFocused()
                            }

                            Keys.onPressed: function(event) {
                                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                    event.accepted = true
                                    return
                                }
                                const shift = !!(event.modifiers & Qt.ShiftModifier)
                                const control = !!(event.modifiers & (Qt.ControlModifier | Qt.MetaModifier))

                                if (event.key === Qt.Key_Menu || (shift && event.key === Qt.Key_F10)) {
                                    if (cellFrame.editing && root.editor) {
                                        event.accepted = root.editor.openTextContextMenuForBlock(root.blockIndex, cellEdit)
                                    } else {
                                        const point = cellEdit.mapToItem(root, 0, cellEdit.height)
                                        event.accepted = root.openCellContextMenu(cellFrame.cellRow, cellFrame.cellColumn, point.x, point.y)
                                    }
                                    return
                                }

                                if (cellFrame.editing) {
                                    const horizontal = event.key === Qt.Key_Left ? -1 : event.key === Qt.Key_Right ? 1 : 0
                                    const vertical = event.key === Qt.Key_Up ? -1 : event.key === Qt.Key_Down ? 1 : 0
                                    const page = event.key === Qt.Key_PageUp ? -1 : event.key === Qt.Key_PageDown ? 1 : 0
                                    if (shift && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                                        event.accepted = root.insertCellNewline(cellFrame.cellRow, cellFrame.cellColumn)
                                    } else if (root.formulaEditing && (horizontal || vertical || page) &&
                                        (shift || root.expectsReference())) {
                                        const row = root.referenceStart >= 0 ? root.referenceRow : root.editingRow
                                        const column = root.referenceStart >= 0 ? root.referenceColumn : root.editingColumn
                                        event.accepted = root.pickReference(page ? root.pageRow(row, page) : root.clampRow(row + vertical),
                                                                            root.clampColumn(column + horizontal), shift, false)
                                    } else if (event.key === Qt.Key_F2) {
                                        root.resetReference()
                                        event.accepted = true
                                    } else if (event.key === Qt.Key_Escape) {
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
                                } else if ((event.matches(StandardKey.Cut) || (control && event.key === Qt.Key_X)) &&
                                           !(root.editor && root.editor.hasCrossBlockSelection)) {
                                    event.accepted = root.cutSelectedCellsToClipboard()
                                } else if ((event.matches(StandardKey.Copy) || (control && event.key === Qt.Key_C)) &&
                                           !(root.editor && root.editor.hasCrossBlockSelection)) {
                                    event.accepted = root.copySelectedCellsToClipboard()
                                } else if (event.matches(StandardKey.Paste) || (control && event.key === Qt.Key_V)) {
                                    event.accepted = root.pasteIntoCells()
                                } else if (control && event.key === Qt.Key_Space) {
                                    event.accepted = root.selectCurrentColumn()
                                } else if (shift && event.key === Qt.Key_Space) {
                                    event.accepted = root.selectCurrentRow()
                                } else if (event.key === Qt.Key_Left) {
                                    event.accepted = (control
                                        ? root.selectCell(root.activeRow, 0, shift)
                                        : root.moveSelection(0, -1, shift)) || shift
                                } else if (event.key === Qt.Key_Right) {
                                    event.accepted = (control
                                        ? root.selectCell(root.activeRow, root.columnCount - 1, shift)
                                        : root.moveSelection(0, 1, shift)) || shift
                                } else if (event.key === Qt.Key_Up) {
                                    event.accepted = (control
                                        ? root.selectCell(0, root.activeColumn, shift)
                                        : root.moveSelection(-1, 0, shift)) || shift
                                } else if (event.key === Qt.Key_Down) {
                                    event.accepted = (control
                                        ? root.selectCell(root.rowCount - 1, root.activeColumn, shift)
                                        : root.moveSelection(1, 0, shift)) || shift
                                } else if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                                    event.accepted = root.movePage(event.key === Qt.Key_PageUp ? -1 : 1, shift)
                                } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                                    event.accepted = root.moveTab(event.key === Qt.Key_Backtab || shift)
                                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                                    event.accepted = shift
                                        ? root.insertCellNewline(cellFrame.cellRow, cellFrame.cellColumn)
                                        : root.moveEnter(false)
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
                                if (root.formulaEditing) {
                                    root.pickReference(cellFrame.cellRow, cellFrame.cellColumn, extend,
                                                       !!(mouse.modifiers & (Qt.ControlModifier | Qt.MetaModifier)))
                                } else root.selectCell(cellFrame.cellRow, cellFrame.cellColumn, extend)
                            }

                            onPositionChanged: function(mouse) {
                                if (!pressed) return
                                const point = mapToItem(tableGrid, mouse.x, mouse.y)
                                const position = root.cellAtPosition(point.x, point.y)
                                if (!position) return
                                dragged = true
                                if (root.formulaEditing) root.pickReference(position.row, position.column, true, false)
                                else root.selectCell(position.row, position.column, true)
                            }

                            onReleased: {
                                if (!dragged && !designatorsMenu.visible && !root.formulaEditing && (PlatformInfo.os === "android" || PlatformInfo.os === "ios")) {
                                    root.beginEdit(cellFrame.cellRow, cellFrame.cellColumn)
                                }
                            }

                            onPressAndHold: function(mouse) {
                                const point = mapToItem(root, mouse.x, mouse.y)
                                root.openCellContextMenu(cellFrame.cellRow, cellFrame.cellColumn, point.x, point.y)
                            }

                            onDoubleClicked: {
                                if (!root.formulaEditing) root.beginEdit(cellFrame.cellRow, cellFrame.cellColumn)
                            }
                        }

                        Rectangle {
                            objectName: "tableRowHeader_" + cellFrame.cellRow
                            visible: cellFrame.cellColumn === 0 && root.headerSize > 0
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: undefined
                                onClicked: function(mouse) { root.selectHeader(cellFrame.cellRow, -1, !!(mouse.modifiers & Qt.ShiftModifier)) }
                            }
                            x: -root.headerSize; width: root.headerSize; height: parent.height
                            color: ThemeManager.surface
                            border.color: ThemeManager.border
                            Text {
                                anchors.centerIn: parent
                                text: cellFrame.cellRow + 1
                                color: ThemeManager.textMuted
                                font.pixelSize: ThemeManager.fontSizeSmall
                            }
                            ResizeArea {
                                objectName: "tableRowHeaderResize_" + cellFrame.cellRow
                                y: parent.height - height / 2
                                width: parent.width; height: 12
                                initialSize: cellFrame.height
                                onResize: function(delta) { root.resizeRow(cellFrame.cellRow, startSize + delta) }
                                onDoubleClicked: root.autoSizeRow(cellFrame.cellRow)
                            }
                        }
                        ResizeArea {
                            objectName: "tableColumnResize_" + cellFrame.cellRow + "_" + cellFrame.cellColumn
                            x: parent.width - width / 2
                            width: 10; height: parent.height
                            horizontal: true
                            onResize: function(delta) { root.resizeColumn(cellFrame.cellColumn, startSize + delta) }
                            initialSize: root.columnWidth(cellFrame.cellColumn)
                            onDoubleClicked: root.autoSizeColumn(cellFrame.cellColumn)
                        }
                        ResizeArea {
                            objectName: "tableRowResize_" + cellFrame.cellRow + "_" + cellFrame.cellColumn
                            y: parent.height - height / 2
                            width: parent.width; height: 10
                            onResize: function(delta) { root.resizeRow(cellFrame.cellRow, startSize + delta) }
                            initialSize: cellFrame.height
                            onDoubleClicked: root.autoSizeRow(cellFrame.cellRow)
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
                text: qsTr("+ Row")
                onClicked: root.addRow()
            }
            TableActionButton {
                objectName: "tableAddColumnButton"
                text: qsTr("+ Column")
                onClicked: root.addColumn()
            }
            TableActionButton {
                text: qsTr("− Row")
                enabled: root.rowCount > 1
                onClicked: root.removeLastRow()
            }
            TableActionButton {
                text: qsTr("− Column")
                enabled: root.columnCount > 1
                onClicked: root.removeLastColumn()
            }
        }
    }

    Menu {
        id: designatorsMenu
        objectName: "tableDesignatorsMenu"
        palette.window: ThemeManager.surface
        palette.base: ThemeManager.surface
        palette.windowText: ThemeManager.text
        palette.text: ThemeManager.text
        palette.buttonText: ThemeManager.text
        palette.highlight: ThemeManager.accent
        palette.highlightedText: ThemeManager.text
        onClosed: {
            const win = root.Window.window
            const focused = win ? win.activeFocusItem : null
            if (root.editingRow < 0 && (!focused || focused === win.contentItem || focused === root)) {
                Qt.callLater(() => root.focusCell(root.activeRow, root.activeColumn))
            }
        }

        MenuItem {
            objectName: "tableCellCut"
            text: qsTr("Cut")
            onTriggered: {
                root.cutSelectedCellsToClipboard()
                Qt.callLater(() => root.focusCell(root.activeRow, root.activeColumn))
            }
        }
        MenuItem {
            objectName: "tableCellCopy"
            text: qsTr("Copy")
            onTriggered: {
                root.copySelectedCellsToClipboard()
                Qt.callLater(() => root.focusCell(root.activeRow, root.activeColumn))
            }
        }
        MenuItem {
            objectName: "tableCellPaste"
            text: qsTr("Paste")
            onTriggered: {
                root.pasteIntoCells()
                Qt.callLater(() => root.focusCell(root.activeRow, root.activeColumn))
            }
        }
        MenuItem {
            objectName: "tableCellDelete"
            text: qsTr("Delete")
            onTriggered: {
                root.clearSelectedCells()
                Qt.callLater(() => root.focusCell(root.activeRow, root.activeColumn))
            }
        }
        MenuSeparator {}
        TableDesignatorsMenu {
            pageId: root.pageId
            enabled: true
        }
        Menu {
            id: cellBordersMenu
            objectName: "tableBordersMenu"
            title: qsTr("Cell borders")
            palette: designatorsMenu.palette
            MenuItem {
                objectName: "tableBordersAll"
                text: qsTr("All borders")
                onTriggered: root.setSelectedBorders(15)
            }
            MenuItem {
                objectName: "tableBordersNone"
                text: qsTr("No borders")
                onTriggered: root.setSelectedBorders(0)
            }
            MenuSeparator {}
            Instantiator {
                model: root.borderSides
                onObjectAdded: function(index, object) { cellBordersMenu.insertItem(index + 3, object) }
                onObjectRemoved: function(index, object) { cellBordersMenu.removeItem(object) }
                delegate: MenuItem {
                    required property var modelData
                    objectName: "tableBorders" + modelData.key
                    text: qsTr(modelData.label)
                    checkable: true
                    checked: root.selectionHasBorder(modelData.bit)
                    onTriggered: root.toggleSelectedBorder(modelData.bit)
                }
            }
        }
        MenuSeparator {}
        MenuItem {
            objectName: "tableFreezeRows"
            text: qsTr("Freeze selected top rows")
            enabled: root.canFreezeSelection
            onTriggered: {
                root.frozenRowCount = root.selectionBottom + 1
                root.emitContent()
            }
        }
        MenuItem {
            objectName: "tableUnfreezeRows"
            text: qsTr("Unfreeze rows")
            enabled: root.frozenRowCount > 0
            onTriggered: {
                root.frozenRowCount = 0
                root.emitContent()
            }
        }
    }

    component ResizeArea: MouseArea {
        property bool horizontal: false
        property real startPosition: 0
        property real startSize: 0
        property real initialSize: 0
        property bool dragInitialized: false
        signal resize(real delta)
        z: 10
        hoverEnabled: true
        preventStealing: true
        cursorShape: horizontal ? Qt.SizeHorCursor : Qt.SizeVerCursor
        onPressed: function(mouse) {
            root.resizing = true
            const point = mapToItem(null, mouse.x, mouse.y)
            startSize = initialSize
            startPosition = horizontal ? point.x : point.y
            dragInitialized = true
        }
        onPositionChanged: function(mouse) {
            if (!pressed || !dragInitialized) return
            const point = mapToItem(null, mouse.x, mouse.y)
            resize((horizontal ? point.x : point.y) - startPosition)
        }
        onReleased: {
            dragInitialized = false
            root.resizing = false
        }
        onCanceled: {
            dragInitialized = false
            root.resizing = false
        }
        Rectangle {
            anchors.centerIn: parent
            width: parent.horizontal ? 2 : parent.width
            height: parent.horizontal ? parent.height : 2
            color: ThemeManager.accent
            visible: parent.containsMouse || parent.pressed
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
        id: cellMeasure
        visible: false
        property var runs: []
        InlineRichTextHighlighter {
            id: measureHighlighter
            document: cellMeasure.textDocument
            runs: cellMeasure.runs
            spellCheckEnabled: false
        }
    }

    TextEdit {
        id: keyCatcher
        visible: false
        text: ""
    }
}
