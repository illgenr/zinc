import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import zinc
import "Calendar.js" as Calendar
import "ImeGuard.js" as ImeGuard

// A month, week or year calendar (like mdcal's Markdown tables) whose days hold short lists:
// its own, or with the journal source, the day pages' items and the dated lines of the notes.
Item {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1
    property string todayIso: Calendar.today()

    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal blockFocused()

    property var calendar: Calendar.normalize(null, todayIso)
    property string lastSerializedContent: ""
    // Day cells by ISO date, for moving focus between items.
    property var _cells: ({})
    // Rebuilt only when the grid changes, so typing in a day never recreates the cells.
    readonly property string periodKey: Calendar.periodKey(calendar)
    readonly property var periods: Calendar.periodsOfKey(periodKey)
    readonly property int itemCount: Calendar.itemCount(calendar)
    readonly property bool _mobilePlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
    // The default locale follows the UI language; reading LocaleManager.language re-evaluates on a switch.
    readonly property var uiLocale: {
        LocaleManager.language
        return Qt.locale()
    }
    readonly property real weekColumnWidth: Math.round(ThemeManager.fontSizeSmall * 2.6)
    readonly property int monthColumns: calendar.view === "year" ? Math.max(1, Math.min(3, Math.floor(width / 460))) : 1
    readonly property real minCellHeight: calendar.view === "week" ? 120 : (calendar.view === "year" ? 48 : 72)

    readonly property bool journalMode: Calendar.isJournal(calendar)
    readonly property string scopePageId: journalMode && calendar.scope === "page" && root.editor && root.editor.pageId
                                          ? root.editor.pageId : ""
    // DataStore.journalEntries() for the shown period: items by date and day page ids by date.
    property var journalDays: ({})
    property var journalPages: ({})
    readonly property int journalItemLimit: calendar.view === "year" ? 2 : 1000

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }

    function loadFromContent() {
        if (root.content === lastSerializedContent) return
        calendar = Calendar.parse(root.content, root.todayIso)
        lastSerializedContent = root.content
    }

    function emitContent() {
        commitTimer.stop()
        const next = Calendar.serialize(calendar)
        if (next === root.content) return
        lastSerializedContent = next
        root.contentEdited(next)
    }

    // Structural changes are committed at once; typing is batched briefly.
    function apply(next, deferred) {
        calendar = next
        if (deferred) commitTimer.restart()
        else emitContent()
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

    // Fields keep their own undo stacks, so route undo/redo to the editor's shared history.
    function forwardUndoKey(event) {
        const ctrl = !!(event.modifiers & (Qt.ControlModifier | Qt.MetaModifier))
        if (!ctrl || (event.key !== Qt.Key_Z && event.key !== Qt.Key_Y)) return false
        if (!root.editor || !("handleEditorKeyEvent" in root.editor)) return false
        if (commitTimer.running) emitContent()
        return root.editor.handleEditorKeyEvent(event)
    }

    // name is "crossPast", "weekNumbers" or "mondayFirst".
    function setOption(name, value) {
        if (name === "mondayFirst") applyStep(Calendar.setMondayFirst(calendar, value))
        else applyStep(Calendar.withFields(calendar, { [name]: !!value }))
    }

    // Deletes the whole calendar block (undoable).
    function deleteBlock() {
        if (commitTimer.running) emitContent()
        if (root.editor && ("deleteBlockAndFocusAt" in root.editor)) root.editor.deleteBlockAndFocusAt(root.blockIndex)
    }

    function refreshJournal() {
        journalRefreshTimer.stop()
        if (!journalMode || typeof DataStore === "undefined" || !DataStore) {
            journalDays = ({})
            journalPages = ({})
            return
        }
        const b = Calendar.bounds(calendar)
        const entries = DataStore.journalEntries(b.first, b.last, scopePageId)
        journalPages = entries.pages || ({})
        journalDays = Calendar.journalByDay(entries)
    }

    // "journal" or "calendar". The calendar's own items move to the day pages.
    function setSource(source) {
        const result = Calendar.setSource(calendar, source)
        if (result.calendar === calendar) return
        if (typeof DataStore !== "undefined" && DataStore) {
            result.moved.forEach(function(item) { DataStore.appendDailyItem(item.date, item.text) })
        }
        applyStep(result.calendar)
        refreshJournal()
    }

    function setPageScope(pageOnly) {
        applyStep(Calendar.withFields(calendar, { scope: pageOnly ? "page" : "all" }))
    }

    // Opens the day's journal page, creating it on first use.
    function openDay(iso) {
        if (root.editor && ("openDatePage" in root.editor)) root.editor.openDatePage(iso)
    }

    function openJournalItem(item) {
        if (item && item.pageId && root.editor && ("navigateToPage" in root.editor)) root.editor.navigateToPage(item.pageId)
    }

    function addJournalItem(iso, text) {
        if (Calendar.isBlank(text) || typeof DataStore === "undefined" || !DataStore) return false
        if (!DataStore.appendDailyItem(iso, text)) return false
        refreshJournal()
        return true
    }

    function shiftPeriod(delta) {
        if (!Calendar.canShift(calendar)) return
        applyStep(Calendar.shift(calendar, delta))
    }

    function focusItem(iso, index, atEnd) {
        const cell = _cells[iso]
        return cell ? cell.focusItem(index, atEnd) : false
    }

    function focusItemLater(iso, index, atEnd) {
        scheduleLater(function() { root.focusItem(iso, index, atEnd) })
    }

    function addItem(iso) {
        if (journalMode) {
            const cell = _cells[iso]
            if (cell) cell.startNewItem()
            return
        }
        const result = Calendar.insertItem(calendar, iso, Calendar.itemsOn(calendar, iso).length, "")
        if (result.index < 0) return
        apply(result.calendar, false)
        focusItemLater(iso, result.index, false)
    }

    function insertItemAfter(iso, index) {
        const result = Calendar.insertItem(calendar, iso, index + 1, "")
        apply(result.calendar, false)
        focusItemLater(iso, result.index, false)
    }

    function setItem(iso, index, text) {
        apply(Calendar.setItem(calendar, iso, index, text), true)
    }

    function removeItemAt(iso, index, focusPrevious) {
        apply(Calendar.removeItem(calendar, iso, index), false)
        if (focusPrevious && index > 0) focusItemLater(iso, index - 1, true)
        else root.forceActiveFocus()
    }

    // An item left blank when focus moves away is dropped (it is never stored anyway).
    function dropIfBlank(iso, index) {
        const items = Calendar.itemsOn(calendar, iso)
        if (index < items.length && Calendar.isBlank(items[index])) apply(Calendar.removeItem(calendar, iso, index), false)
    }

    function localDate(iso) {
        const parts = iso.split("-").map(Number)
        return new Date(parts[0], parts[1] - 1, parts[2])
    }

    function periodTitle() {
        if (calendar.view === "year") return String(calendar.year)
        if (calendar.view === "week") {
            const period = periods[0]
            //: Date range of a calendar week, e.g. "10/25/26 – 10/31/26"
            return qsTr("%1 – %2")
                .arg(localDate(period.first).toLocaleDateString(uiLocale, Locale.ShortFormat))
                .arg(localDate(period.last).toLocaleDateString(uiLocale, Locale.ShortFormat))
        }
        //: Month and year above a calendar. A Qt date format: MMMM is the month name, yyyy the year.
        return localDate(periods[0].first).toLocaleDateString(uiLocale, qsTr("MMMM yyyy"))
    }

    function previousLabel() {
        if (calendar.view === "week") return qsTr("Previous week")
        return calendar.view === "year" ? qsTr("Previous year") : qsTr("Previous month")
    }

    function nextLabel() {
        if (calendar.view === "week") return qsTr("Next week")
        return calendar.view === "year" ? qsTr("Next year") : qsTr("Next month")
    }

    Component.onCompleted: {
        loadFromContent()
        refreshJournal()
    }
    onContentChanged: loadFromContent()
    onPeriodKeyChanged: refreshJournal()
    onJournalModeChanged: refreshJournal()
    onScopePageIdChanged: refreshJournal()

    // Notes change while the calendar is open (typing, sync); the refresh waits for a pause.
    Timer {
        id: journalRefreshTimer
        interval: 300
        onTriggered: root.refreshJournal()
    }

    Connections {
        target: typeof DataStore !== "undefined" ? DataStore : null
        enabled: root.journalMode
        ignoreUnknownSignals: true
        function onPageContentChanged() { journalRefreshTimer.restart() }
        function onPagesChanged() { journalRefreshTimer.restart() }
        function onJournalPathPatternChanged() { journalRefreshTimer.restart() }
    }

    Timer {
        id: commitTimer
        interval: 150
        onTriggered: root.emitContent()
    }

    // Keeps "today" (and the crossed-out days) current across midnight.
    Timer {
        interval: 60000
        repeat: true
        running: root.visible
        onTriggered: root.todayIso = Calendar.today()
    }

    implicitHeight: card.implicitHeight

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

    component DayCell: Rectangle {
        id: cell
        property var dayInfo: ({ iso: "", day: 0, inPeriod: false })
        property real cellWidth: 0
        readonly property string iso: dayInfo.iso
        readonly property var items: root.calendar.days[iso] || []
        readonly property var journalItems: root.journalMode && dayInfo.inPeriod ? (root.journalDays[iso] || []) : []
        readonly property string dayPageId: root.journalMode ? (root.journalPages[iso] || "") : ""
        property bool adding: false
        readonly property bool isToday: dayInfo.inPeriod && iso === root.todayIso
        readonly property bool crossed: root.calendar.crossPast && dayInfo.inPeriod && Calendar.isPast(iso, root.todayIso)
        readonly property real contentHeight: cellColumn.implicitHeight + ThemeManager.spacingTiny * 2

        objectName: dayInfo.inPeriod ? "calendarDay_" + iso : ""
        Layout.preferredWidth: cellWidth
        Layout.minimumWidth: cellWidth
        Layout.maximumWidth: cellWidth
        Layout.fillHeight: true
        implicitHeight: Math.max(root.minCellHeight, contentHeight)
        color: !dayInfo.inPeriod ? ThemeManager.background
             : (cellHover.hovered ? ThemeManager.surfaceHover : ThemeManager.surface)

        function focusItem(index, atEnd) {
            const row = itemRepeater.itemAt(index)
            return row ? row.focusField(atEnd) : false
        }

        function startNewItem() {
            adding = true
            newItemField.forceActiveFocus()
        }

        // Adds what was typed to the day page; the field stays open for the next item.
        function commitNewItem() {
            const text = newItemField.text
            newItemField.text = ""
            if (!Calendar.isBlank(text)) root.addJournalItem(iso, text)
        }

        Component.onCompleted: if (dayInfo.inPeriod) root._cells[iso] = cell
        Component.onDestruction: if (root._cells[iso] === cell) delete root._cells[iso]

        HoverHandler { id: cellHover }

        // A double click (or a tap on touch screens) on a day starts a new item.
        MouseArea {
            anchors.fill: parent
            enabled: cell.dayInfo.inPeriod
            onDoubleClicked: root.addItem(cell.iso)
            onClicked: if (root._mobilePlatform) root.addItem(cell.iso)
        }

        // Drawn under the text, so a crossed-out day's items stay readable.
        Canvas {
            id: crossCanvas
            objectName: cell.dayInfo.inPeriod ? "calendarCross_" + cell.iso : ""
            anchors.fill: parent
            visible: cell.crossed
            opacity: 0.5
            property color strokeColor: ThemeManager.textMuted
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = strokeColor
                ctx.lineWidth = 1.5
                ctx.beginPath()
                ctx.moveTo(4, 4)
                ctx.lineTo(width - 4, height - 4)
                ctx.moveTo(width - 4, 4)
                ctx.lineTo(4, height - 4)
                ctx.stroke()
            }
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            onVisibleChanged: if (visible) requestPaint()
            onStrokeColorChanged: requestPaint()
        }

        ColumnLayout {
            id: cellColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: ThemeManager.spacingTiny
            spacing: 1

            RowLayout {
                Layout.fillWidth: true
                spacing: 0

                Rectangle {
                    implicitWidth: Math.max(implicitHeight, dayNumber.implicitWidth + ThemeManager.spacingSmall)
                    implicitHeight: dayNumber.implicitHeight + 2
                    radius: height / 2
                    color: cell.isToday ? ThemeManager.accent
                         : (dayLink.containsMouse ? ThemeManager.surfaceActive : "transparent")

                    // In the journal a day number opens the day's page.
                    MouseArea {
                        id: dayLink
                        objectName: cell.dayInfo.inPeriod && root.journalMode ? "calendarDayLink_" + cell.iso : ""
                        anchors.fill: parent
                        enabled: root.journalMode && cell.dayInfo.inPeriod
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.openDay(cell.iso)
                        ToolTip.visible: containsMouse
                        ToolTip.delay: 500
                        ToolTip.text: cell.dayPageId !== "" ? qsTr("Open the day's page") : qsTr("Create the day's page")
                    }

                    Text {
                        id: dayNumber
                        anchors.centerIn: parent
                        // A week can span two months; its first of the month names the month.
                        text: root.calendar.view === "week" && cell.dayInfo.day === 1
                              ? root.localDate(cell.iso).toLocaleDateString(root.uiLocale, qsTr("MMM d"))
                              : String(cell.dayInfo.day)
                        color: cell.isToday ? "white"
                             : (!cell.dayInfo.inPeriod || cell.crossed ? ThemeManager.textMuted : ThemeManager.textSecondary)
                        opacity: cell.dayInfo.inPeriod ? 1 : 0.6
                        font.family: ThemeManager.fontFamily
                        font.pixelSize: ThemeManager.fontSizeSmall
                        font.weight: cell.isToday || cell.dayPageId !== "" ? Font.DemiBold : Font.Normal
                        font.underline: cell.dayPageId !== "" && !cell.isToday
                    }
                }

                Item { Layout.fillWidth: true; implicitHeight: 1 }

                GhostButton {
                    objectName: cell.dayInfo.inPeriod ? "calendarAdd_" + cell.iso : ""
                    leftPadding: ThemeManager.spacingTiny
                    rightPadding: ThemeManager.spacingTiny
                    topPadding: 0
                    bottomPadding: 0
                    text: "+"
                    visible: cell.dayInfo.inPeriod
                    opacity: cellHover.hovered || root._mobilePlatform ? 1 : 0
                    enabled: opacity > 0
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Add item")
                    onClicked: root.addItem(cell.iso)
                }
            }

            Repeater {
                id: itemRepeater
                model: cell.dayInfo.inPeriod && !root.journalMode ? cell.items.length : 0
                delegate: RowLayout {
                    id: itemRow
                    required property int index
                    Layout.fillWidth: true
                    spacing: 2

                    function focusField(atEnd) {
                        itemField.forceActiveFocus()
                        itemField.cursorPosition = atEnd ? itemField.length : 0
                        return true
                    }

                    Text {
                        Layout.alignment: Qt.AlignTop
                        topPadding: 1
                        text: "•"
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }

                    Basic.TextArea {
                        id: itemField
                        objectName: "calendarItem_" + cell.iso + "_" + itemRow.index
                        Layout.fillWidth: true
                        text: cell.items[itemRow.index] || ""
                        wrapMode: TextEdit.Wrap
                        color: cell.crossed ? ThemeManager.textSecondary : ThemeManager.text
                        selectionColor: ThemeManager.accentLight
                        selectedTextColor: ThemeManager.text
                        font.family: ThemeManager.fontFamily
                        font.pixelSize: ThemeManager.fontSizeSmall
                        leftPadding: 1
                        rightPadding: 1
                        topPadding: 0
                        bottomPadding: 0
                        selectByMouse: true
                        activeFocusOnTab: true
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: itemField.activeFocus ? ThemeManager.background : "transparent"
                            border.width: itemField.activeFocus ? 1 : 0
                            border.color: ThemeManager.accent
                        }
                        onTextChanged: {
                            if (activeFocus && text !== (cell.items[itemRow.index] || "")) root.setItem(cell.iso, itemRow.index, text)
                        }
                        onActiveFocusChanged: {
                            if (activeFocus) {
                                root.blockFocused()
                                return
                            }
                            if (commitTimer.running) root.emitContent()
                            const iso = cell.iso
                            const index = itemRow.index
                            root.scheduleLater(function() { root.dropIfBlank(iso, index) })
                        }
                        Keys.onPressed: function(event) {
                            if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                                event.accepted = true
                                return
                            }
                            const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                            if (enter && !(event.modifiers & Qt.ShiftModifier)) {
                                // Enter starts the next item; on an empty item it ends the list.
                                if (Calendar.isBlank(text)) root.removeItemAt(cell.iso, itemRow.index, false)
                                else root.insertItemAfter(cell.iso, itemRow.index)
                            } else if (event.key === Qt.Key_Backspace && length === 0) {
                                root.removeItemAt(cell.iso, itemRow.index, true)
                            } else if (event.key === Qt.Key_Escape) {
                                root.forceActiveFocus()
                            } else {
                                event.accepted = root.forwardUndoKey(event)
                                return
                            }
                            event.accepted = true
                        }
                    }
                }
            }

            // Journal items are read-only here: a click opens the page they are on.
            Repeater {
                model: cell.journalItems.slice(0, root.journalItemLimit)
                delegate: RowLayout {
                    id: journalRow
                    required property var modelData
                    required property int index
                    readonly property bool reference: modelData.kind === "reference"
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        Layout.alignment: Qt.AlignTop
                        topPadding: 1
                        text: journalRow.modelData.todo ? (journalRow.modelData.checked ? "☑" : "☐") : "•"
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }

                    Text {
                        objectName: "calendarJournalItem_" + cell.iso + "_" + journalRow.index
                        Layout.fillWidth: true
                        text: journalRow.modelData.text
                        wrapMode: Text.Wrap
                        maximumLineCount: root.calendar.view === "year" ? 1 : 3
                        elide: Text.ElideRight
                        color: journalRow.modelData.checked || cell.crossed ? ThemeManager.textMuted
                             : (journalRow.reference ? ThemeManager.textSecondary : ThemeManager.text)
                        font.family: ThemeManager.fontFamily
                        font.pixelSize: ThemeManager.fontSizeSmall
                        font.italic: journalRow.reference
                        font.strikeout: journalRow.modelData.checked
                        leftPadding: 1

                        MouseArea {
                            id: journalItemMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.openJournalItem(journalRow.modelData)
                            ToolTip.visible: containsMouse
                            ToolTip.delay: 500
                            ToolTip.text: journalRow.modelData.pageTitle
                        }
                    }
                }
            }

            Text {
                objectName: cell.dayInfo.inPeriod ? "calendarJournalMore_" + cell.iso : ""
                visible: cell.journalItems.length > root.journalItemLimit
                //: More journal items on a calendar day than fit, e.g. "+3 more"
                text: qsTr("+%1 more").arg(cell.journalItems.length - root.journalItemLimit)
                color: ThemeManager.textMuted
                font.family: ThemeManager.fontFamily
                font.pixelSize: ThemeManager.fontSizeSmall
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.openDay(cell.iso)
                }
            }

            Basic.TextArea {
                id: newItemField
                objectName: cell.dayInfo.inPeriod ? "calendarNewItem_" + cell.iso : ""
                Layout.fillWidth: true
                visible: cell.adding
                wrapMode: TextEdit.Wrap
                color: ThemeManager.text
                selectionColor: ThemeManager.accentLight
                selectedTextColor: ThemeManager.text
                font.family: ThemeManager.fontFamily
                font.pixelSize: ThemeManager.fontSizeSmall
                leftPadding: 1
                rightPadding: 1
                topPadding: 0
                bottomPadding: 0
                //: Placeholder of the field that adds an item to a day's journal page
                placeholderText: qsTr("New item")
                placeholderTextColor: ThemeManager.textMuted
                background: Rectangle {
                    radius: ThemeManager.radiusSmall
                    color: ThemeManager.background
                    border.width: 1
                    border.color: ThemeManager.accent
                }
                onActiveFocusChanged: {
                    if (activeFocus) {
                        root.blockFocused()
                        return
                    }
                    cell.commitNewItem()
                    cell.adding = false
                }
                Keys.onPressed: function(event) {
                    if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                        event.accepted = true
                        return
                    }
                    const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                    if (enter && !(event.modifiers & Qt.ShiftModifier)) {
                        // Enter adds the item; on an empty field it closes it.
                        if (Calendar.isBlank(text)) root.forceActiveFocus()
                        else cell.commitNewItem()
                    } else if (event.key === Qt.Key_Escape) {
                        text = ""
                        root.forceActiveFocus()
                    } else {
                        return
                    }
                    event.accepted = true
                }
            }
        }
    }

    component MonthGrid: ColumnLayout {
        id: monthGrid
        property var period: ({ month: 0, weeks: [] })
        property int periodIndex: 0
        readonly property real weekColumn: root.calendar.weekNumbers ? root.weekColumnWidth + 1 : 0
        readonly property real cellWidth: Math.max(0, Math.floor((width - 2 - weekColumn - 6) / 7))
        spacing: ThemeManager.spacingTiny

        Text {
            visible: root.calendar.view === "year"
            text: root.uiLocale.standaloneMonthName(monthGrid.period.month - 1, Locale.LongFormat)
            color: ThemeManager.text
            font.family: ThemeManager.fontFamily
            font.pixelSize: ThemeManager.fontSizeNormal
            font.weight: Font.DemiBold
        }

        RowLayout {
            Layout.leftMargin: 1
            spacing: 1

            Text {
                visible: root.calendar.weekNumbers
                Layout.preferredWidth: root.weekColumnWidth
                horizontalAlignment: Text.AlignHCenter
                //: Header of the calendar's week-number column (short for "week")
                text: qsTr("Wk")
                color: ThemeManager.textMuted
                font.family: ThemeManager.fontFamily
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Repeater {
                model: 7
                delegate: Text {
                    required property int index
                    readonly property int weekday: Calendar.weekdayOrder(root.calendar.mondayFirst)[index]
                    objectName: monthGrid.periodIndex === 0 ? "calendarWeekday_" + index : ""
                    Layout.preferredWidth: monthGrid.cellWidth
                    horizontalAlignment: Text.AlignHCenter
                    text: root.uiLocale.dayName(weekday, Locale.ShortFormat)
                    color: ThemeManager.textSecondary
                    elide: Text.ElideRight
                    font.family: ThemeManager.fontFamily
                    font.pixelSize: ThemeManager.fontSizeSmall
                    font.weight: Font.DemiBold
                }
            }
        }

        // The 1px gaps between cells show this background as grid lines.
        Item {
            Layout.fillWidth: true
            implicitHeight: weeksColumn.implicitHeight + 2

            // Exactly as wide as the whole-pixel cells, so no background strip shows at the edge.
            Rectangle {
                width: weeksColumn.implicitWidth + 2
                height: parent.height
                color: ThemeManager.borderLight
                radius: ThemeManager.radiusSmall
            }

            ColumnLayout {
                id: weeksColumn
                x: 1
                y: 1
                spacing: 1

                Repeater {
                    model: monthGrid.period.weeks
                    delegate: RowLayout {
                        id: weekRow
                        required property var modelData
                        required property int index
                        spacing: 1

                        Rectangle {
                            visible: root.calendar.weekNumbers
                            Layout.preferredWidth: root.weekColumnWidth
                            Layout.fillHeight: true
                            color: ThemeManager.background

                            Text {
                                objectName: "calendarWeekNumber_" + monthGrid.periodIndex + "_" + weekRow.index
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.top: parent.top
                                anchors.topMargin: ThemeManager.spacingTiny + 1
                                text: String(weekRow.modelData.number)
                                color: ThemeManager.textMuted
                                font.family: ThemeManager.fontFamily
                                font.pixelSize: ThemeManager.fontSizeSmall
                            }
                        }

                        Repeater {
                            model: weekRow.modelData.days
                            delegate: DayCell {
                                required property var modelData
                                dayInfo: modelData
                                cellWidth: monthGrid.cellWidth
                            }
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        id: card
        width: parent.width
        implicitHeight: body.implicitHeight + ThemeManager.spacingMedium * 2
        radius: ThemeManager.radiusLarge
        color: ThemeManager.surface
        border.width: keyCatcher.activeFocus ? 2 : 1
        border.color: keyCatcher.activeFocus ? ThemeManager.accent : ThemeManager.borderLight

        ColumnLayout {
            id: body
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingSmall

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Text {
                    objectName: "calendarTitle"
                    Layout.fillWidth: true
                    leftPadding: ThemeManager.spacingTiny
                    text: root.periodTitle()
                    color: ThemeManager.text
                    elide: Text.ElideRight
                    font.family: ThemeManager.fontFamily
                    font.pixelSize: ThemeManager.fontSizeLarge
                    font.weight: Font.DemiBold
                }

                // The period can change only while the calendar is empty, as the items belong to its days.
                GhostButton {
                    objectName: "calendarPrevious"
                    visible: root.itemCount === 0
                    text: "‹"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: root.previousLabel()
                    onClicked: root.shiftPeriod(-1)
                }

                GhostButton {
                    objectName: "calendarNext"
                    visible: root.itemCount === 0
                    text: "›"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: root.nextLabel()
                    onClicked: root.shiftPeriod(1)
                }

                GhostButton {
                    objectName: "calendarMenuButton"
                    text: "•••"
                    onClicked: calendarMenu.popup(this, 0, height)
                }
            }

            GridLayout {
                Layout.fillWidth: true
                columns: root.monthColumns
                columnSpacing: ThemeManager.spacingMedium
                rowSpacing: ThemeManager.spacingMedium

                Repeater {
                    model: root.periods
                    delegate: MonthGrid {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.alignment: Qt.AlignTop
                        period: modelData
                        periodIndex: index
                    }
                }
            }
        }
    }

    // Each option follows the calendar state, so a click never leaves `checked` out of sync.
    Menu {
        id: calendarMenu
        objectName: "calendarMenu"
        MenuItem {
            objectName: "calendarCrossPastToggle"
            text: qsTr("Cross out past days")
            checkable: true
            checked: root.calendar.crossPast
            onTriggered: {
                root.setOption("crossPast", !root.calendar.crossPast)
                checked = Qt.binding(function() { return root.calendar.crossPast })
            }
        }
        MenuItem {
            objectName: "calendarMondayFirstToggle"
            text: qsTr("Start week on Monday")
            checkable: true
            checked: root.calendar.mondayFirst
            // A week view moves by a day; it keeps a day that has items rather than drop them.
            enabled: Calendar.canSetMondayFirst(root.calendar, !root.calendar.mondayFirst)
            onTriggered: {
                root.setOption("mondayFirst", !root.calendar.mondayFirst)
                checked = Qt.binding(function() { return root.calendar.mondayFirst })
            }
        }
        MenuItem {
            objectName: "calendarWeekNumbersToggle"
            text: qsTr("Show week numbers")
            checkable: true
            checked: root.calendar.weekNumbers
            onTriggered: {
                root.setOption("weekNumbers", !root.calendar.weekNumbers)
                checked = Qt.binding(function() { return root.calendar.weekNumbers })
            }
        }
        MenuSeparator {}
        // The days show the journal: day pages and dated lines from the notes.
        MenuItem {
            objectName: "calendarJournalToggle"
            text: qsTr("Show journal")
            checkable: true
            checked: root.journalMode
            onTriggered: {
                root.setSource(root.journalMode ? "calendar" : "journal")
                checked = Qt.binding(function() { return root.journalMode })
            }
        }
        MenuItem {
            objectName: "calendarPageScopeToggle"
            text: qsTr("Only notes under this page")
            checkable: true
            enabled: root.journalMode
            checked: root.calendar.scope === "page"
            onTriggered: {
                root.setPageScope(root.calendar.scope !== "page")
                checked = Qt.binding(function() { return root.calendar.scope === "page" })
            }
        }
        MenuSeparator {}
        MenuItem {
            objectName: "calendarDeleteItem"
            text: qsTr("Delete calendar")
            onTriggered: root.deleteBlock()
        }
    }

    // Holds the focus when the calendar itself, not one of its days, is focused (arrowing onto it,
    // Shift+arrow selection, just after inserting it), so editor keys keep working there.
    TextEdit {
        id: keyCatcher
        visible: false
        readOnly: true
        text: ""

        onActiveFocusChanged: if (activeFocus) root.blockFocused()

        Keys.onPressed: function(event) {
            if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                event.accepted = true
                return
            }
            if (root.editor && ("handleEditorKeyEvent" in root.editor) && root.editor.handleEditorKeyEvent(event)) {
                event.accepted = true
                return
            }
            const plain = !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            if (plain && (event.key === Qt.Key_Backspace || event.key === Qt.Key_Delete)) {
                event.accepted = true
                // Removing this delegate while its key event is dispatched could tear it down mid-event.
                root.scheduleLater(root.deleteBlock)
            } else if (plain && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                event.accepted = true
                root.enterPressed()
            }
        }
    }

    property alias textControl: keyCatcher
}
