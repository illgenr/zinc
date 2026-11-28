import QtQuick
import QtQuick.Controls
import zinc

// Completion popup and hover tip of a code editor (plan/language-providers.md, milestone 4).
// Language-agnostic: it only talks to a controller that answers requestCompletions/requestHover
// (SchemeReplController) and shows what comes back. Nothing here starts a session: requests are
// answered from what already exists (static names, a running idle session, a service).
//
// Keys (CodeBlock hands them over through handleKey / accept): Ctrl+Space opens the list, Up/Down/
// PageUp/PageDown move, Return/Enter/Tab accept (never Ctrl+Return: that stays Run), Escape
// closes. Typing an identifier character opens it after a short pause when `automatic` is on.
// Accepting replaces the identifier through the editor's own document (one undo step).
Item {
    id: root
    objectName: "codeAssist"

    // Wiring, set by CodeBlock.
    property Item edit: null                 // the TextEdit
    property var controller: null            // answers requestCompletions / requestHover
    property string cellId: ""
    property string fence: ""
    property bool automatic: true            // as-you-type completion
    property int autoDelayMs: 140
    property int hoverDelayMs: 450

    readonly property bool active: !!controller && cellId !== "" && fence !== "" && !!edit
    readonly property bool popupOpen: popup.visible
    readonly property bool hoverOpen: hoverTip.visible
    property var items: []
    property int currentIndex: 0
    // The editor's state, reported to the controller so late answers can be recognised as stale.
    property real revision: 0

    property real _ticket: -1                // the completion query being shown
    property real _requestRevision: -1
    property int _requestCursor: -1
    property real _hoverTicket: -1
    property real _hoverRevision: -1
    property bool _typing: false             // the last text change came from typed characters
    property point _pointer: Qt.point(0, 0)

    function _charAt(index) {
        return index >= 0 && index < edit.text.length ? edit.text.charAt(index) : ""
    }

    // Identifier characters for the "is the caret in a word" test; the language's own rules decide
    // what the answers contain, this only decides whether to ask.
    function _isWordChar(ch) {
        return ch !== "" && !/[\s()\[\]{}",;'`]/.test(ch)
    }

    // Called by CodeBlock for every key press before its own handling; true when consumed.
    function handleKey(event) {
        if (!active) return false
        if (event.key === Qt.Key_Space && (event.modifiers & Qt.ControlModifier)
                && !(event.modifiers & (Qt.ShiftModifier | Qt.AltModifier | Qt.MetaModifier))) {
            request(true)
            return true
        }
        if (!popup.visible) {
            if (event.text.length > 0 && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))) {
                _typing = true
            }
            return false
        }
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) return false
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                || (event.key === Qt.Key_Tab && !(event.modifiers & Qt.ShiftModifier))) {
            return accept()  // false (nothing to accept) lets the key do its usual thing
        }
        if (event.key === Qt.Key_Down) { move(1); return true }
        if (event.key === Qt.Key_Up) { move(-1); return true }
        if (event.key === Qt.Key_PageDown) { move(6); return true }
        if (event.key === Qt.Key_PageUp) { move(-6); return true }
        if (event.key === Qt.Key_Escape) { close(); return true }
        if (event.text.length > 0) _typing = true
        return false
    }

    function move(delta) {
        if (items.length === 0) return
        currentIndex = Math.max(0, Math.min(items.length - 1, currentIndex + delta))
        listView.positionViewAtIndex(currentIndex, ListView.Contain)
    }

    // Opens or refreshes the list for the caret. `explicit` also lists names for an empty prefix.
    function request(explicit) {
        if (!active) return
        hideHover()
        _requestRevision = revision
        _requestCursor = edit.cursorPosition
        const answer = controller.requestCompletions(cellId, fence, edit.text, edit.cursorPosition,
                                                     revision, explicit === true)
        if (!answer || answer.ticket === undefined) { close(); return }
        _ticket = answer.ticket
        showItems(answer.items || [])
    }

    function showItems(list) {
        const previous = items.length > 0 && currentIndex < items.length ? items[currentIndex].label : ""
        items = list
        let next = 0
        for (let i = 0; i < list.length && previous !== ""; i++) {
            if (list[i].label === previous) { next = i; break }
        }
        currentIndex = next
        if (list.length === 0) {
            popup.close()
            return
        }
        placePopup()
        if (!popup.visible) popup.open()
        listView.positionViewAtIndex(next, ListView.Contain)
    }

    function placePopup() {
        if (!edit || items.length === 0) return
        const first = items[0]
        const rect = edit.positionToRectangle(Math.max(0, Math.min(edit.text.length, first.start)))
        popup.x = Math.max(0, Math.min(rect.x, edit.width - popup.width))
        popup.y = rect.y + rect.height + 2
    }

    function close() {
        popup.close()
        items = []
        _ticket = -1
        if (controller && cellId !== "") controller.cancelAssist(cellId)
    }

    function hideHover() {
        hoverTimer.stop()
        hoverTip.close()
        _hoverTicket = -1
    }

    // Replaces the identifier with the chosen suggestion; false when nothing is chosen or the text
    // no longer is what the query saw.
    function accept() {
        if (!popup.visible || items.length === 0 || currentIndex >= items.length) return false
        if (revision !== _requestRevision || edit.cursorPosition !== _requestCursor) {
            // The list is for an older document or caret: ask again now (the static answer is
            // immediate) rather than apply it somewhere else.
            refreshTimer.stop()
            request(false)
            if (!popup.visible || items.length === 0) return false
        }
        const item = items[currentIndex]
        const text = edit.text
        if (item.start < 0 || item.end > text.length || item.start > item.end) return false
        if (!controller.replaceRange(edit.textDocument, item.start, item.end,
                                     text.substring(item.start, item.end), item.insertText)) return false
        edit.cursorPosition = item.start + item.insertText.length
        close()
        return true
    }

    // CodeBlock calls this whenever the text or the caret changed.
    function documentChanged() {
        if (!active) return
        revision += 1
        controller.noteDocumentState(cellId, revision, edit.cursorPosition)
        hideHover()
        const touchingWord = _isWordChar(_charAt(edit.cursorPosition - 1))
        if (popup.visible) {
            if (touchingWord) refreshTimer.restart()
            else close()
        } else if (_typing && automatic && touchingWord) {
            refreshTimer.restart()
        }
        _typing = false
    }

    function caretMoved() {
        if (!active) return
        controller.noteDocumentState(cellId, revision, edit.cursorPosition)
        if (popup.visible && edit.cursorPosition !== _requestCursor) {
            if (_isWordChar(_charAt(edit.cursorPosition - 1)) || _isWordChar(_charAt(edit.cursorPosition))) {
                refreshTimer.restart()
            } else {
                close()
            }
        }
    }

    function pointerMoved(point) {
        if (!active) return
        _pointer = point
        hideHover()
        if (!popup.visible) hoverTimer.restart()
    }

    function pointerLeft() { hideHover() }

    function cancel() {
        refreshTimer.stop()
        hideHover()
        if (popup.visible || items.length > 0) close()
        else if (controller && cellId !== "") controller.cancelAssist(cellId)
    }

    Timer {
        id: refreshTimer
        interval: root.autoDelayMs
        onTriggered: if (root.active && root.edit.activeFocus) root.request(false)
    }

    Timer {
        id: hoverTimer
        interval: root.hoverDelayMs
        onTriggered: {
            if (!root.active || popup.visible) return
            const pos = root.edit.positionAt(root._pointer.x, root._pointer.y)
            const gap = root.edit.positionToRectangle(pos)
            if (root._pointer.y < gap.y || root._pointer.y > gap.y + gap.height) return
            const index = root._pointer.x < gap.x ? pos - 1 : pos  // the character under the pointer
            if (!root._isWordChar(root._charAt(index))) return
            root._hoverRevision = root.revision
            const answer = root.controller.requestHover(root.cellId, root.fence, root.edit.text, index,
                                                        root.revision)
            if (!answer || answer.ticket === undefined) return
            root._hoverTicket = answer.ticket
            root.showHover(answer.hover)
        }
    }

    function showHover(hover) {
        if (!hover || !hover.contents || root.revision !== root._hoverRevision || popup.visible) return
        hoverLabel.text = hover.contents
        const rect = edit.positionToRectangle(Math.max(0, hover.start))
        hoverTip.x = Math.max(0, Math.min(rect.x, edit.width - 40))
        hoverTip.y = rect.y + rect.height + 4
        hoverTip.open()
    }

    Connections {
        target: root.controller
        function onAssistCompletions(id, ticket, list, pending) {
            if (id !== root.cellId || ticket !== root._ticket) return
            // Still the same document and caret as when it was asked.
            if (root.revision !== root._requestRevision || root.edit.cursorPosition !== root._requestCursor) return
            root.showItems(list)
        }
        function onAssistHover(id, ticket, hover, pending) {
            if (id !== root.cellId || ticket !== root._hoverTicket) return
            root.showHover(hover)
        }
        function onRunningChanged(id, running) {
            if (id === root.cellId && running) root.cancel()
        }
    }

    Connections {
        target: root.edit
        function onActiveFocusChanged() { if (!root.edit.activeFocus) root.cancel() }
    }

    Popup {
        id: popup
        objectName: "completionPopup"
        parent: root.edit
        focus: false
        modal: false
        padding: 2
        closePolicy: Popup.NoAutoClose
        width: Math.min(root.edit ? root.edit.width : 360, 420)
        // The height follows the content: the list rows and, when the chosen item has one, its
        // description.

        background: Rectangle {
            color: ThemeManager.surface
            border.color: ThemeManager.border
            radius: ThemeManager.radiusSmall
        }

        contentItem: Column {
            ListView {
                id: listView
                objectName: "completionList"
                width: parent.width
                height: Math.min(8, Math.max(1, root.items.length)) * 24
                clip: true
                interactive: false
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Completion suggestions")
                model: root.items
                currentIndex: root.currentIndex
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    height: 24
                    color: index === root.currentIndex ? ThemeManager.accentLight : "transparent"
                    Row {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        spacing: 10
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData.label
                            color: ThemeManager.text
                            font.family: ThemeManager.monoFontFamily
                            font.pixelSize: ThemeManager.fontSizeNormal
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.max(0, parent.width - x - 6)
                            text: modelData.detail
                            elide: Text.ElideRight
                            color: ThemeManager.textSecondary
                            font.family: ThemeManager.monoFontFamily
                            font.pixelSize: ThemeManager.fontSizeSmall
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: { root.currentIndex = index; root.accept() }
                    }
                }
            }
            Text {
                id: docArea
                objectName: "completionDoc"
                width: parent.width
                visible: text !== ""
                leftPadding: 6
                rightPadding: 6
                topPadding: 2
                wrapMode: Text.Wrap
                text: root.items.length > 0 && root.currentIndex < root.items.length
                      ? (root.items[root.currentIndex].documentation || "") : ""
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
            }
        }
    }

    Popup {
        id: hoverTip
        objectName: "hoverTip"
        parent: root.edit
        focus: false
        modal: false
        padding: 6
        closePolicy: Popup.NoAutoClose
        width: Math.min(hoverLabel.implicitWidth + padding * 2, 440)
        background: Rectangle {
            color: ThemeManager.surface
            border.color: ThemeManager.border
            radius: ThemeManager.radiusSmall
        }
        contentItem: Text {
            id: hoverLabel
            objectName: "hoverText"
            width: 428
            wrapMode: Text.Wrap
            color: ThemeManager.text
            font.family: ThemeManager.monoFontFamily
            font.pixelSize: ThemeManager.fontSizeSmall
        }
    }
}
