import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import zinc
import "RecurringList.js" as RecurringList
import "ImeGuard.js" as ImeGuard
import "../Placeholders.js" as Placeholders

// A reusable checklist (e.g. groceries): checked items drop into a "Checked" section and can be
// re-added with one tap, keeping their extra column values such as quantity.
Item {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1

    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal blockFocused()

    property var list: RecurringList.normalize(null)
    property string lastSerializedContent: ""
    property int dragIndex: -1
    property int contextColumn: -1
    property int flashIndex: -1
    readonly property int activeCount: RecurringList.activeCount(list)
    readonly property int doneCount: list.items.length - activeCount
    readonly property int columnCount: list.columns.length
    readonly property bool _mobilePlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
    readonly property real extraColumnWidth: Math.max(56, Math.min(112, width * 0.16))
    readonly property real leadingWidth: handleWidth + checkSize + ThemeManager.spacingSmall
    readonly property real handleWidth: _mobilePlatform ? 0 : 14
    readonly property real checkSize: Math.round(ThemeManager.fontSizeNormal * 1.45)
    readonly property real trailingWidth: Math.round(ThemeManager.fontSizeNormal * 1.8)
    readonly property var addSuggestions: RecurringList.suggestions(list, addField.text, 6)

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }

    function loadFromContent() {
        if (root.content === lastSerializedContent) return
        list = RecurringList.parse(root.content)
        lastSerializedContent = root.content
    }

    function emitContent() {
        commitTimer.stop()
        const next = RecurringList.serialize(list)
        if (next === root.content) return
        lastSerializedContent = next
        root.contentEdited(next)
    }

    // Structural changes are committed at once; typing is batched briefly.
    function apply(next, deferred) {
        list = next
        if (deferred) commitTimer.restart()
        else emitContent()
    }

    function rowAt(index) {
        if (index < 0) return null
        if (index < activeCount) return activeRepeater.itemAt(index)
        return doneRepeater.itemAt(index - activeCount)
    }

    function focusItem(index, column, atEnd) {
        const row = rowAt(index)
        if (!row || !row.focusCell) return false
        return row.focusCell(column === undefined ? 0 : column, atEnd)
    }

    function focusItemLater(index, column, atEnd) {
        scheduleLater(function() { root.focusItem(index, column, atEnd) })
    }

    function focusAddField() {
        addField.forceActiveFocus()
        return true
    }

    function focusEntry(fromBottom) {
        if (fromBottom || activeCount === 0) return focusAddField()
        return focusItem(0, 0, false)
    }

    function leaveUp() {
        if (root.editor && root.blockIndex > 0 && ("focusBlockAtEnd" in root.editor)) {
            root.editor.focusBlockAtEnd(root.blockIndex - 1)
            return true
        }
        titleField.forceActiveFocus()
        return true
    }

    function leaveDown() {
        const count = root.editor && root.editor.blocksModel ? root.editor.blocksModel.count : 0
        if (root.editor && ("focusBlockAtStart" in root.editor) && root.blockIndex + 1 < count) {
            root.editor.focusBlockAtStart(root.blockIndex + 1)
            return true
        }
        if (root.editor && ("handleEnterPressedAt" in root.editor)) {
            root.editor.handleEnterPressedAt(root.blockIndex)
            return true
        }
        return false
    }

    function setCell(index, column, text) {
        apply(RecurringList.setCell(list, index, column, text), true)
    }

    function toggleDone(index) {
        const item = list.items[index]
        if (!item) return
        const result = RecurringList.setDone(list, index, !item.done)
        apply(result.list, false)
        if (!item.done) return
        flash(result.index)
    }

    function flash(index) {
        flashIndex = index
        flashTimer.restart()
    }

    function insertItemAfter(index) {
        const result = RecurringList.insertItem(list, index + 1, "")
        apply(result.list, false)
        focusItemLater(result.index, 0, false)
    }

    function removeItemAndFocus(index) {
        apply(RecurringList.removeItem(list, index), false)
        if (index > 0) focusItemLater(index - 1, 0, true)
        else if (activeCount > 0) focusItemLater(0, 0, false)
        else focusAddField()
    }

    function moveItemBy(index, delta, column) {
        const result = RecurringList.moveItem(list, index, index + delta)
        if (result.index === index) return
        apply(result.list, false)
        focusItemLater(result.index, column, true)
    }

    function submitNewItem(text) {
        if (String(text || "").trim().length === 0) return false
        const result = RecurringList.addOrRestore(list, text)
        apply(result.list, false)
        flash(result.index)
        return true
    }

    function restoreSuggestion(index) {
        const result = RecurringList.setDone(list, index, false)
        apply(result.list, false)
        flash(result.index)
        addField.text = ""
        focusAddField()
    }

    function addColumn() {
        apply(RecurringList.addColumn(list, Placeholders.recurringListColumnName(columnCount + 1)), false)
        scheduleLater(function() {
            const header = headerRepeater.itemAt(root.columnCount - 1)
            if (header) header.beginEdit()
        })
    }

    // Closes the editor's open typing step so the next edit can be undone on its own.
    function sealUndoStep() {
        if (commitTimer.running) emitContent()
        if (root.editor && ("finalizeTypingMacro" in root.editor)) root.editor.finalizeTypingMacro()
    }

    // Applies a structural change as its own undo step.
    function applyStep(next) {
        sealUndoStep()
        apply(next, false)
        sealUndoStep()
    }

    function removeColumn(column) {
        const next = RecurringList.removeColumn(list, column)
        if (next === list) return false
        applyStep(next)
        return true
    }

    function setProgressVisible(shown) {
        applyStep(RecurringList.withFields(list, { hideProgress: !shown }))
    }

    function removeColumnAndFocus(column) {
        if (!removeColumn(column)) return false
        scheduleLater(function() {
            const header = headerRepeater.itemAt(column - 1)
            if (header) header.focusAtEnd()
        })
        return true
    }

    // Fields keep their own undo stacks, so route undo/redo to the editor's shared history.
    function forwardUndoKey(event) {
        const ctrl = !!(event.modifiers & (Qt.ControlModifier | Qt.MetaModifier))
        if (!ctrl || (event.key !== Qt.Key_Z && event.key !== Qt.Key_Y)) return false
        if (!root.editor || !("handleEditorKeyEvent" in root.editor)) return false
        if (commitTimer.running) emitContent()
        return root.editor.handleEditorKeyEvent(event)
    }

    function openColumnMenu(column, item, x, y) {
        contextColumn = column
        const p = item.mapToItem(root, x, y)
        columnMenu.popup(root, p.x, p.y)
    }

    function dragTo(rootY) {
        if (dragIndex < 0) return
        const lo = list.items[dragIndex].done ? activeCount : 0
        const hi = list.items[dragIndex].done ? list.items.length - 1 : activeCount - 1
        let target = hi
        for (let i = lo; i <= hi; ++i) {
            const row = rowAt(i)
            if (!row) continue
            if (rootY < row.mapToItem(root, 0, row.height / 2).y) {
                target = i
                break
            }
        }
        if (target === dragIndex) return
        const result = RecurringList.moveItem(list, dragIndex, target)
        list = result.list
        dragIndex = result.index
    }

    function endDrag() {
        if (dragIndex < 0) return
        dragIndex = -1
        emitContent()
    }

    Component.onCompleted: loadFromContent()
    onContentChanged: loadFromContent()

    Timer {
        id: commitTimer
        interval: 150
        onTriggered: root.emitContent()
    }

    Timer {
        id: flashTimer
        interval: 900
        onTriggered: root.flashIndex = -1
    }

    implicitHeight: card.implicitHeight

    // Shared item editor look: no chrome until focused, so rows read as a clean list.
    // Fields use the Basic style: Material (Android) floats the placeholder above filled fields.
    component CellField: Basic.TextField {
        id: cell
        color: ThemeManager.text
        placeholderTextColor: ThemeManager.textPlaceholder
        selectionColor: ThemeManager.accentLight
        selectedTextColor: ThemeManager.text
        font.family: ThemeManager.fontFamily
        font.pixelSize: ThemeManager.fontSizeNormal
        leftPadding: ThemeManager.spacingTiny
        rightPadding: ThemeManager.spacingTiny
        topPadding: ThemeManager.spacingTiny
        bottomPadding: ThemeManager.spacingTiny
        selectByMouse: true
        activeFocusOnTab: true
        background: Rectangle {
            radius: ThemeManager.radiusSmall
            color: cell.activeFocus ? ThemeManager.background : "transparent"
            border.width: cell.activeFocus ? 1 : 0
            border.color: ThemeManager.accent
        }
        onActiveFocusChanged: if (activeFocus) root.blockFocused()
        onEditingFinished: if (commitTimer.running) root.emitContent()
    }

    // Round check button; filled with an accent tick once the item is checked off.
    component CheckCircle: Rectangle {
        id: circle
        property bool checked: false
        signal toggled()
        implicitWidth: root.checkSize
        implicitHeight: root.checkSize
        radius: width / 2
        color: checked ? ThemeManager.accent : (checkMouse.containsMouse ? ThemeManager.accentLight : "transparent")
        border.width: checked ? 0 : 1.5
        border.color: checkMouse.containsMouse ? ThemeManager.accent : ThemeManager.textMuted
        Behavior on color { ColorAnimation { duration: ThemeManager.animationFast } }

        Text {
            anchors.centerIn: parent
            text: "✓"
            color: circle.checked ? "white" : ThemeManager.accent
            opacity: circle.checked ? 1 : (checkMouse.containsMouse ? 0.7 : 0)
            font.pixelSize: Math.round(circle.width * 0.62)
            font.bold: true
        }

        MouseArea {
            id: checkMouse
            anchors.fill: parent
            anchors.margins: -4
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: circle.toggled()
        }
    }

    component GhostButton: AbstractButton {
        id: ghost
        property color tint: ThemeManager.textSecondary
        padding: ThemeManager.spacingTiny
        leftPadding: ThemeManager.spacingSmall
        rightPadding: ThemeManager.spacingSmall
        activeFocusOnTab: false
        hoverEnabled: true
        contentItem: Text {
            text: ghost.text
            color: ghost.hovered ? ThemeManager.text : ghost.tint
            font.family: ThemeManager.fontFamily
            font.pixelSize: ThemeManager.fontSizeSmall
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: height / 2
            color: ghost.down ? ThemeManager.surfaceActive : (ghost.hovered ? ThemeManager.surfaceHover : "transparent")
        }
    }

    Rectangle {
        id: card
        width: parent.width
        implicitHeight: body.implicitHeight + ThemeManager.spacingMedium * 2
        radius: ThemeManager.radiusLarge
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.borderLight

        ColumnLayout {
            id: body
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingTiny

            // Title, progress and actions.
            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Basic.TextField {
                    id: titleField
                    objectName: "recurringListTitle"
                    Layout.fillWidth: true
                    text: root.list.title
                    placeholderText: qsTr("Recurring list")
                    color: ThemeManager.text
                    placeholderTextColor: ThemeManager.textMuted
                    font.family: ThemeManager.fontFamily
                    font.pixelSize: ThemeManager.fontSizeLarge
                    font.weight: Font.DemiBold
                    leftPadding: ThemeManager.spacingTiny
                    rightPadding: 0
                    topPadding: 0
                    bottomPadding: 0
                    activeFocusOnTab: false
                    background: Item {}
                    onTextEdited: root.apply(RecurringList.withFields(root.list, { title: text }), true)
                    onActiveFocusChanged: if (activeFocus) root.blockFocused()
                    Keys.onPressed: function(event) {
                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                            event.accepted = true
                            return
                        }
                        if (event.key === Qt.Key_Down || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            event.accepted = root.focusEntry(false)
                        } else if (event.key === Qt.Key_Up) {
                            event.accepted = root.leaveUp()
                        } else {
                            event.accepted = root.forwardUndoKey(event)
                        }
                    }
                }

                // "N to get": the count is live, the words after it are an editable label.
                Rectangle {
                    id: progressPill
                    objectName: "recurringListProgress"
                    readonly property bool allDone: root.activeCount === 0 && !progressLabelField.activeFocus
                    visible: root.list.items.length > 0 && !root.list.hideProgress
                    implicitHeight: progressRow.implicitHeight + ThemeManager.spacingTiny
                    implicitWidth: progressRow.implicitWidth + ThemeManager.spacingMedium
                    radius: height / 2
                    color: allDone ? Qt.rgba(0.18, 0.63, 0.26, 0.16) : ThemeManager.accentLight

                    Row {
                        id: progressRow
                        anchors.centerIn: parent
                        spacing: 0

                        Text {
                            objectName: "recurringListProgressCount"
                            anchors.verticalCenter: parent.verticalCenter
                            text: progressPill.allDone ? qsTr("All done") : String(root.activeCount)
                            color: progressPill.allDone ? ThemeManager.success : ThemeManager.accent
                            font.family: ThemeManager.fontFamily
                            font.pixelSize: ThemeManager.fontSizeSmall
                            font.weight: Font.Medium
                        }

                        Basic.TextField {
                            id: progressLabelField
                            objectName: "recurringListProgressLabel"
                            anchors.verticalCenter: parent.verticalCenter
                            visible: !progressPill.allDone
                            text: RecurringList.displayProgressLabel(root.list.progressLabel)
                            //: Placeholder for the word after the remaining-items count, e.g. "3 to get"
                            placeholderText: activeFocus ? qsTr("label") : ""
                            color: ThemeManager.accent
                            placeholderTextColor: ThemeManager.textPlaceholder
                            selectionColor: ThemeManager.accentLight
                            selectedTextColor: ThemeManager.text
                            font.family: ThemeManager.fontFamily
                            font.pixelSize: ThemeManager.fontSizeSmall
                            font.weight: Font.Medium
                            leftPadding: text.length > 0 || activeFocus ? 3 : 0
                            rightPadding: 0
                            topPadding: 0
                            bottomPadding: 0
                            selectByMouse: true
                            activeFocusOnTab: false
                            background: Item {}
                            onTextEdited: root.apply(RecurringList.withFields(root.list, { progressLabel: text }), true)
                            onEditingFinished: if (commitTimer.running) root.emitContent()
                            onActiveFocusChanged: if (activeFocus) root.blockFocused()
                            Keys.onPressed: function(event) {
                                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                    event.accepted = true
                                    return
                                }
                                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Down) {
                                    if (commitTimer.running) root.emitContent()
                                    event.accepted = root.focusEntry(false)
                                } else if (event.key === Qt.Key_Escape) {
                                    if (commitTimer.running) root.emitContent()
                                    titleField.forceActiveFocus()
                                    event.accepted = true
                                } else {
                                    event.accepted = root.forwardUndoKey(event)
                                }
                            }
                        }
                    }
                }

                GhostButton {
                    objectName: "recurringListMenuButton"
                    text: "•••"
                    onClicked: listMenu.popup(this, 0, height)
                }
            }

            // Column headers: the first names the item, the rest are user columns (Qty, Store, ...).
            RowLayout {
                id: headerRow
                Layout.fillWidth: true
                Layout.topMargin: ThemeManager.spacingTiny
                spacing: ThemeManager.spacingTiny
                visible: root.columnCount > 1 || root.list.items.length > 0

                Item { Layout.preferredWidth: root.leadingWidth; implicitHeight: 1 }

                Repeater {
                    id: headerRepeater
                    model: root.columnCount
                    delegate: Item {
                        id: headerCell
                        required property int index
                        Layout.fillWidth: index === 0
                        Layout.preferredWidth: index === 0 ? -1 : root.extraColumnWidth
                        implicitHeight: headerField.implicitHeight

                        function beginEdit() {
                            headerField.forceActiveFocus()
                            headerField.selectAll()
                        }

                        function focusAtEnd() {
                            headerField.forceActiveFocus()
                            headerField.cursorPosition = headerField.text.length
                        }

                        Basic.TextField {
                            id: headerField
                            objectName: "recurringListHeader_" + headerCell.index
                            anchors.fill: parent
                            text: root.list.columns[headerCell.index] || ""
                            placeholderText: headerCell.index === 0 ? qsTr("Item") : qsTr("Column")
                            horizontalAlignment: headerCell.index === 0 ? Text.AlignLeft : Text.AlignHCenter
                            color: ThemeManager.textSecondary
                            placeholderTextColor: ThemeManager.textPlaceholder
                            font.family: ThemeManager.fontFamily
                            font.pixelSize: ThemeManager.fontSizeSmall
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.6
                            leftPadding: ThemeManager.spacingTiny
                            rightPadding: ThemeManager.spacingTiny + (removeColumnButton.visible ? removeColumnButton.width : 0)
                            topPadding: 2
                            bottomPadding: 2
                            activeFocusOnTab: false
                            background: Rectangle {
                                radius: ThemeManager.radiusSmall
                                color: headerField.activeFocus ? ThemeManager.background : "transparent"
                            }
                            onTextEdited: root.apply(RecurringList.renameColumn(root.list, headerCell.index, text), true)
                            onEditingFinished: if (commitTimer.running) root.emitContent()
                            Keys.onReturnPressed: function(event) {
                                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                    event.accepted = true
                                    return
                                }
                                root.focusEntry(false)
                            }
                            Keys.onEnterPressed: function(event) {
                                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                    event.accepted = true
                                    return
                                }
                                root.focusEntry(false)
                            }
                            Keys.onPressed: function(event) {
                                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                    event.accepted = true
                                    return
                                }
                                if (event.key === Qt.Key_Backspace && headerCell.index > 0 && text.length === 0) {
                                    event.accepted = root.removeColumnAndFocus(headerCell.index)
                                } else {
                                    event.accepted = root.forwardUndoKey(event)
                                }
                            }
                        }

                        // Shown while a removable title is being edited; never takes focus so a tap
                        // does not hide it before the click lands.
                        AbstractButton {
                            id: removeColumnButton
                            objectName: headerCell.index > 0 ? "recurringListRemoveColumn_" + headerCell.index : ""
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.round(ThemeManager.fontSizeSmall * 1.5)
                            height: width
                            visible: headerCell.index > 0 && (headerField.activeFocus || pressed)
                            focusPolicy: Qt.NoFocus
                            hoverEnabled: true
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Delete column")
                            contentItem: Text {
                                text: "−"
                                color: removeColumnButton.hovered ? ThemeManager.text : ThemeManager.textSecondary
                                font.family: ThemeManager.fontFamily
                                font.pixelSize: ThemeManager.fontSizeNormal
                                font.weight: Font.DemiBold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                radius: width / 2
                                color: removeColumnButton.down ? ThemeManager.surfaceActive
                                     : (removeColumnButton.hovered ? ThemeManager.surfaceHover : "transparent")
                            }
                            onClicked: root.removeColumnAndFocus(headerCell.index)
                        }

                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            onTapped: function(eventPoint) {
                                root.openColumnMenu(headerCell.index, headerCell, eventPoint.position.x, eventPoint.position.y)
                            }
                        }
                        TapHandler {
                            acceptedDevices: PointerDevice.TouchScreen
                            onLongPressed: root.openColumnMenu(headerCell.index, headerCell, point.position.x, point.position.y)
                        }
                    }
                }

                GhostButton {
                    objectName: "recurringListAddColumn"
                    Layout.preferredWidth: root.trailingWidth
                    text: "+"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Add column")
                    onClicked: root.addColumn()
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: ThemeManager.borderLight
                visible: headerRow.visible
            }

            // Items still to get.
            Column {
                id: activeColumn
                Layout.fillWidth: true

                Repeater {
                    id: activeRepeater
                    model: root.activeCount
                    delegate: Rectangle {
                        id: activeRow
                        required property int index
                        readonly property var item: root.list.items[index] || ({ cells: [] })
                        readonly property bool rowFocused: primaryField.activeFocus || extraFocus
                        property bool extraFocus: false
                        width: activeColumn.width
                        implicitHeight: activeLayout.implicitHeight + 4
                        radius: ThemeManager.radiusMedium
                        color: root.dragIndex === index || root.flashIndex === index ? ThemeManager.accentLight
                             : (rowHover.hovered || rowFocused ? ThemeManager.surfaceHover : "transparent")
                        Behavior on color { ColorAnimation { duration: ThemeManager.animationNormal } }

                        function fieldAt(column) {
                            if (column <= 0) return primaryField
                            const holder = extraRepeater.itemAt(column - 1)
                            return holder ? holder : primaryField
                        }

                        function focusCell(column, atEnd) {
                            const field = fieldAt(column)
                            field.forceActiveFocus()
                            field.cursorPosition = atEnd ? field.text.length : 0
                            return true
                        }

                        function handleKey(event, column) {
                            const field = fieldAt(column)
                            const ctrl = !!(event.modifiers & (Qt.ControlModifier | Qt.MetaModifier))
                            const alt = !!(event.modifiers & Qt.AltModifier)
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && ctrl) {
                                root.toggleDone(index)
                                root.focusItemLater(Math.min(index, root.activeCount - 1), column, true)
                            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                                if (column === 0) root.insertItemAfter(index)
                                else if (index + 1 < root.activeCount) root.focusItem(index + 1, column, true)
                                else root.focusAddField()
                            } else if (alt && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                                root.moveItemBy(index, event.key === Qt.Key_Up ? -1 : 1, column)
                            } else if (event.key === Qt.Key_Up) {
                                if (index > 0) root.focusItem(index - 1, column, true)
                                else titleField.forceActiveFocus()
                            } else if (event.key === Qt.Key_Down) {
                                if (index + 1 < root.activeCount) root.focusItem(index + 1, column, true)
                                else root.focusAddField()
                            } else if (event.key === Qt.Key_Backspace && column === 0 && field.text.length === 0) {
                                root.removeItemAndFocus(index)
                            } else {
                                event.accepted = root.forwardUndoKey(event)
                                return
                            }
                            event.accepted = true
                        }

                        HoverHandler { id: rowHover }

                        RowLayout {
                            id: activeLayout
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: ThemeManager.spacingTiny

                            Text {
                                Layout.preferredWidth: root.handleWidth
                                visible: !root._mobilePlatform
                                text: "⋮⋮"
                                color: ThemeManager.textMuted
                                opacity: rowHover.hovered || root.dragIndex === activeRow.index ? 1 : 0
                                font.pixelSize: ThemeManager.fontSizeSmall
                                horizontalAlignment: Text.AlignHCenter
                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -4
                                    cursorShape: root.dragIndex >= 0 ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                    preventStealing: true
                                    onPressed: root.dragIndex = activeRow.index
                                    onPositionChanged: function(mouse) { root.dragTo(mapToItem(root, mouse.x, mouse.y).y) }
                                    onReleased: root.endDrag()
                                    onCanceled: root.endDrag()
                                }
                            }

                            CheckCircle {
                                objectName: "recurringListCheck_" + activeRow.index
                                Layout.leftMargin: ThemeManager.spacingTiny
                                Layout.rightMargin: ThemeManager.spacingTiny
                                checked: false
                                onToggled: root.toggleDone(activeRow.index)
                            }

                            CellField {
                                id: primaryField
                                objectName: "recurringListItem_" + activeRow.index
                                Layout.fillWidth: true
                                text: activeRow.item.cells[0] || ""
                                placeholderText: qsTr("Item")
                                onTextEdited: root.setCell(activeRow.index, 0, text)
                                Keys.onPressed: function(event) {
                                    if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                        event.accepted = true
                                        return
                                    }
                                    activeRow.handleKey(event, 0)
                                }
                            }

                            Repeater {
                                id: extraRepeater
                                model: Math.max(0, root.columnCount - 1)
                                delegate: CellField {
                                    required property int index
                                    readonly property int column: index + 1
                                    Layout.preferredWidth: root.extraColumnWidth
                                    horizontalAlignment: Text.AlignHCenter
                                    text: activeRow.item.cells[column] || ""
                                    placeholderText: rowHover.hovered || activeFocus ? "–" : ""
                                    color: ThemeManager.textSecondary
                                    onTextEdited: root.setCell(activeRow.index, column, text)
                                    onActiveFocusChanged: activeRow.extraFocus = activeFocus
                                    Keys.onPressed: function(event) {
                                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                            event.accepted = true
                                            return
                                        }
                                        activeRow.handleKey(event, column)
                                    }
                                }
                            }

                            GhostButton {
                                Layout.preferredWidth: root.trailingWidth
                                text: "×"
                                opacity: rowHover.hovered || activeRow.rowFocused || root._mobilePlatform ? 1 : 0
                                enabled: opacity > 0
                                onClicked: root.apply(RecurringList.removeItem(root.list, activeRow.index), false)
                            }
                        }
                    }
                }
            }

            // Quick-add row; typing the name of a checked item offers to bring it back.
            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingTiny

                Item { Layout.preferredWidth: root.handleWidth; visible: !root._mobilePlatform; implicitHeight: 1 }

                Text {
                    Layout.preferredWidth: root.checkSize
                    Layout.leftMargin: ThemeManager.spacingTiny
                    Layout.rightMargin: ThemeManager.spacingTiny
                    text: "+"
                    color: addField.activeFocus ? ThemeManager.accent : ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeLarge
                    horizontalAlignment: Text.AlignHCenter
                }

                CellField {
                    id: addField
                    objectName: "recurringListAddField"
                    Layout.fillWidth: true
                    placeholderText: root.doneCount > 0 ? qsTr("Add item or re-add a checked one") : qsTr("Add item")
                    Keys.onPressed: function(event) {
                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                            event.accepted = true
                            return
                        }
                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            if (root.submitNewItem(text)) text = ""
                            else root.leaveDown()
                        } else if (event.key === Qt.Key_Up) {
                            if (root.activeCount > 0) root.focusItem(root.activeCount - 1, 0, true)
                            else titleField.forceActiveFocus()
                        } else if (event.key === Qt.Key_Down) {
                            root.leaveDown()
                        } else if (event.key === Qt.Key_Escape && text.length > 0) {
                            text = ""
                        } else {
                            event.accepted = root.forwardUndoKey(event)
                            return
                        }
                        event.accepted = true
                    }
                }

                Item { Layout.preferredWidth: root.trailingWidth; implicitHeight: 1 }
            }

            Flow {
                objectName: "recurringListSuggestions"
                Layout.fillWidth: true
                Layout.leftMargin: root.leadingWidth + ThemeManager.spacingTiny
                spacing: ThemeManager.spacingTiny
                visible: root.addSuggestions.length > 0

                Repeater {
                    model: root.addSuggestions
                    delegate: AbstractButton {
                        id: chip
                        required property var modelData
                        hoverEnabled: true
                        activeFocusOnTab: false
                        padding: ThemeManager.spacingTiny
                        leftPadding: ThemeManager.spacingSmall
                        rightPadding: ThemeManager.spacingSmall
                        contentItem: Text {
                            text: "+ " + chip.modelData.name
                            color: ThemeManager.accent
                            font.family: ThemeManager.fontFamily
                            font.pixelSize: ThemeManager.fontSizeSmall
                        }
                        background: Rectangle {
                            radius: height / 2
                            color: chip.hovered ? ThemeManager.accentLight : "transparent"
                            border.width: 1
                            border.color: ThemeManager.accentLight
                        }
                        onClicked: root.restoreSuggestion(chip.modelData.index)
                    }
                }
            }

            // Checked items, kept for next time.
            RowLayout {
                id: doneHeader
                objectName: "recurringListDoneHeader"
                Layout.fillWidth: true
                Layout.topMargin: ThemeManager.spacingSmall
                visible: root.doneCount > 0
                spacing: ThemeManager.spacingSmall

                AbstractButton {
                    id: collapseButton
                    Layout.fillWidth: true
                    hoverEnabled: true
                    activeFocusOnTab: false
                    padding: ThemeManager.spacingTiny
                    contentItem: RowLayout {
                        spacing: ThemeManager.spacingSmall
                        ChevronIcon {
                            pixelSize: ThemeManager.fontSizeSmall
                            rotation: root.list.doneCollapsed ? 90 : 180
                            color: ThemeManager.textMuted
                        }
                        Text {
                            text: qsTr("Checked")
                            color: collapseButton.hovered ? ThemeManager.text : ThemeManager.textSecondary
                            font.family: ThemeManager.fontFamily
                            font.pixelSize: ThemeManager.fontSizeSmall
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.6
                        }
                        Rectangle {
                            implicitWidth: Math.max(implicitHeight, doneCountText.implicitWidth + ThemeManager.spacingSmall)
                            implicitHeight: doneCountText.implicitHeight + 2
                            radius: height / 2
                            color: ThemeManager.surfaceActive
                            Text {
                                id: doneCountText
                                anchors.centerIn: parent
                                text: root.doneCount
                                color: ThemeManager.textSecondary
                                font.family: ThemeManager.fontFamily
                                font.pixelSize: ThemeManager.fontSizeSmall
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }
                    background: Item {}
                    onClicked: root.apply(RecurringList.withFields(root.list, { doneCollapsed: !root.list.doneCollapsed }), false)
                }

                GhostButton {
                    objectName: "recurringListUncheckAll"
                    text: qsTr("Re-add all")
                    tint: ThemeManager.accent
                    onClicked: root.apply(RecurringList.uncheckAll(root.list), false)
                }
            }

            Column {
                id: doneColumn
                Layout.fillWidth: true
                visible: root.doneCount > 0 && !root.list.doneCollapsed

                Repeater {
                    id: doneRepeater
                    model: root.doneCount
                    delegate: Rectangle {
                        id: doneRow
                        required property int index
                        readonly property int itemIndex: root.activeCount + index
                        readonly property var item: root.list.items[itemIndex] || ({ cells: [] })
                        width: doneColumn.width
                        implicitHeight: doneLayout.implicitHeight + 4
                        radius: ThemeManager.radiusMedium
                        color: root.dragIndex === itemIndex ? ThemeManager.accentLight
                             : (doneHover.hovered ? ThemeManager.surfaceHover : "transparent")

                        function focusCell() {
                            restoreButton.forceActiveFocus()
                            return true
                        }

                        HoverHandler { id: doneHover }

                        RowLayout {
                            id: doneLayout
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: ThemeManager.spacingTiny

                            Item { Layout.preferredWidth: root.handleWidth; visible: !root._mobilePlatform; implicitHeight: 1 }

                            CheckCircle {
                                objectName: "recurringListDoneCheck_" + doneRow.index
                                Layout.leftMargin: ThemeManager.spacingTiny
                                Layout.rightMargin: ThemeManager.spacingTiny
                                checked: true
                                opacity: 0.75
                                onToggled: root.toggleDone(doneRow.itemIndex)
                            }

                            Text {
                                Layout.fillWidth: true
                                leftPadding: ThemeManager.spacingTiny
                                topPadding: ThemeManager.spacingTiny
                                bottomPadding: ThemeManager.spacingTiny
                                text: doneRow.item.cells[0] || qsTr("Untitled")
                                color: ThemeManager.textMuted
                                font.family: ThemeManager.fontFamily
                                font.pixelSize: ThemeManager.fontSizeNormal
                                font.strikeout: true
                                elide: Text.ElideRight
                                TapHandler { onDoubleTapped: root.toggleDone(doneRow.itemIndex) }
                            }

                            Repeater {
                                model: Math.max(0, root.columnCount - 1)
                                delegate: Text {
                                    required property int index
                                    Layout.preferredWidth: root.extraColumnWidth
                                    horizontalAlignment: Text.AlignHCenter
                                    text: doneRow.item.cells[index + 1] || ""
                                    color: ThemeManager.textMuted
                                    font.family: ThemeManager.fontFamily
                                    font.pixelSize: ThemeManager.fontSizeNormal
                                    elide: Text.ElideRight
                                }
                            }

                            GhostButton {
                                id: restoreButton
                                objectName: "recurringListRestore_" + doneRow.index
                                Layout.preferredWidth: root.trailingWidth
                                opacity: doneHover.hovered || activeFocus || root._mobilePlatform ? 1 : 0
                                contentItem: Item {
                                    implicitHeight: ThemeManager.fontSizeNormal
                                    ChevronIcon {
                                        anchors.centerIn: parent
                                        pixelSize: ThemeManager.fontSizeNormal
                                        color: ThemeManager.accent
                                    }
                                }
                                ToolTip.visible: hovered
                                ToolTip.delay: 500
                                ToolTip.text: qsTr("Add back to list")
                                onClicked: root.toggleDone(doneRow.itemIndex)
                            }
                        }
                    }
                }
            }
        }
    }

    Menu {
        id: listMenu
        MenuItem { text: qsTr("Add column"); onTriggered: root.addColumn() }
        MenuItem {
            objectName: "recurringListProgressToggle"
            text: qsTr("Show progress")
            checkable: true
            checked: !root.list.hideProgress
            // Driven by the list state, so a click never leaves `checked` out of sync.
            onTriggered: {
                root.setProgressVisible(root.list.hideProgress)
                checked = Qt.binding(function() { return !root.list.hideProgress })
            }
        }
        MenuItem {
            text: qsTr("Re-add all checked items")
            enabled: root.doneCount > 0
            onTriggered: root.apply(RecurringList.uncheckAll(root.list), false)
        }
        MenuItem {
            text: qsTr("Delete checked items")
            enabled: root.doneCount > 0
            onTriggered: root.apply(RecurringList.clearDone(root.list), false)
        }
    }

    Menu {
        id: columnMenu
        MenuItem {
            text: qsTr("Rename column")
            onTriggered: {
                const header = headerRepeater.itemAt(root.contextColumn)
                if (header) header.beginEdit()
            }
        }
        MenuItem { text: qsTr("Add column"); onTriggered: root.addColumn() }
        MenuItem {
            text: qsTr("Delete column")
            enabled: root.contextColumn > 0
            onTriggered: root.removeColumn(root.contextColumn)
        }
    }

    TextEdit {
        id: keyCatcher
        visible: false
        text: ""
    }

    property alias textControl: keyCatcher
}
