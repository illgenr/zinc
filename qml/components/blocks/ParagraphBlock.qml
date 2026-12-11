import QtQuick
import QtQuick.Controls
import zinc
import "BlockRenderStyle.js" as BlockRenderStyle
import "LinkInteraction.js" as LinkInteraction
import "ImeGuard.js" as ImeGuard
import "../TextPosition.js" as TextPosition

Item {
    id: root
    

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    property string content: ""
    property var editor: null
    property int blockIndex: -1
    property bool multiBlockSelectionActive: false
    
    signal contentEdited(string newContent)
    signal enterPressed()
    signal backspaceOnEmpty()
    signal indentRequested()
    signal outdentRequested()
    signal moveUpRequested()
    signal moveDownRequested()
    signal blockFocused()
    
    readonly property bool showRendered: root.editor && root.editor.renderBlocksWhenNotFocused
        && !(textEdit && textEdit.activeFocus)
        && (!textEdit || root.editor.contextMenuTextControl !== textEdit)
    // Set once the block is focused, selected or edited; until then only `rendered` exists.
    property bool _editRequested: false
    readonly property bool editableNeeded: root._editRequested || !root.editor || !root.editor.renderBlocksWhenNotFocused
    readonly property Item textEdit: textEditLoader.item
    property var inlineRuns: []
    property var typingAttrs: ({})
    property string currentLinkHref: ""
    property int _expandedLinkStart: -1
    property int _expandedLinkSuffix: -1
    readonly property bool _mobilePlatform: PlatformInfo.os === "android" || PlatformInfo.os === "ios"

    property string _lastAppliedMarkup: ""
    property string _lastPlainText: ""
    property bool _syncingFromModel: false

    function markdownForRender() {
        const raw = root.content || ""
        const withTaskMarkers = raw.replace(/\\[(\\s|x|X)\\]/g, (m, v) => (v === "x" || v === "X") ? "☑" : "☐")
        return withTaskMarkers
    }

    function htmlForRender() {
        const markdown = root.markdownForRender()
        const pageTitles = DataStore.pageTitles
        if (BlockRenderStyle.isListText(markdown)) {
            return BlockRenderStyle.plainListText(markdown,
                                                  ThemeManager.fontFamily,
                                                  ThemeManager.fontSizeNormal,
                                                  "",
                                                  text => Cmark.toInlineHtml(text, pageTitles))
        }
        return BlockRenderStyle.bodyText(Cmark.toHtml(markdown, pageTitles),
                                         ThemeManager.fontFamily,
                                         ThemeManager.fontSizeNormal,
                                         "")
    }

    // Builds the editable TextEdit if needed (the Loader creates it synchronously) and returns it.
    function ensureTextControl() {
        root._editRequested = true
        return textEditLoader.item
    }

    function openContextMenuAt(localX, localY) {
        root.ensureTextControl()
        const pos = textEdit.positionAt(localX, localY)
        const link = root.linkInfoAt(pos)
        if (!link || !link.href || link.href === "") {
            if (root.editor && root.editor.openTextContextMenuForBlock) {
                root.editor.openTextContextMenuForBlock(root.blockIndex, textEdit, localX, localY)
            }
            return
        }
        textEdit.forceActiveFocus()
        textEdit.cursorPosition = Math.max(link.start || 0, Math.min(pos, link.end || pos))
        root.currentLinkHref = link.href || ""
        const menu = linkContextMenu.ensure()
        menu.x = localX
        menu.y = localY
        menu.open()
    }

    function currentLineStart() {
        const before = textEdit.text.substring(0, textEdit.cursorPosition)
        const newline = before.lastIndexOf("\n")
        return newline < 0 ? 0 : newline + 1
    }

    function currentLineText() {
        const start = currentLineStart()
        const end = textEdit.text.indexOf("\n", start)
        return end < 0 ? textEdit.text.substring(start) : textEdit.text.substring(start, end)
    }

    function currentLineIsListItem() {
        const line = currentLineText()
        return /^\s*(?:[-*•]\s+|\d+[.)]\s+)/.test(line)
    }

    function indentCurrentListLine() {
        if (!currentLineIsListItem()) return false
        const start = currentLineStart()
        textEdit.insert(start, "  ")
        textEdit.cursorPosition = textEdit.cursorPosition + 2
        return true
    }

    function outdentCurrentListLine() {
        if (!currentLineIsListItem()) return false
        const start = currentLineStart()
        const line = currentLineText()
        const removeCount = line.startsWith("  ") ? 2 : (line.startsWith(" ") ? 1 : 0)
        if (removeCount <= 0) return true
        textEdit.remove(start, start + removeCount)
        textEdit.cursorPosition = Math.max(start, textEdit.cursorPosition - removeCount)
        return true
    }

    implicitHeight: Math.max((showRendered || !textEdit ? rendered.implicitHeight : textEdit.contentHeight) + ThemeManager.spacingSmall * 2, 32)

    function _syncFromMarkup() {
        if (root._syncingFromModel) return
        const markup = root.content || ""
        if (markup === root._lastAppliedMarkup) return
        root._syncingFromModel = true
        const parsed = InlineRichText.parse(markup, DataStore.pageTitles)
        const plain = parsed && ("text" in parsed) ? (parsed.text || "") : ""
        root.inlineRuns = parsed && ("runs" in parsed) ? (parsed.runs || []) : []
        root._lastAppliedMarkup = markup
        if (!textEdit) {
            // The editable TextEdit picks up _lastPlainText when it is built.
            root._lastPlainText = plain
            root._syncingFromModel = false
            return
        }
        const cursorPos = textEdit.cursorPosition
        const wasAtEnd = cursorPos === textEdit.text.length
        const textChanged = textEdit.text !== plain
        root._lastPlainText = plain
        if (textChanged) {
            root._expandedLinkStart = -1
            root._expandedLinkSuffix = -1
        }
        if (textEdit.text !== plain) textEdit.text = plain
        if (textChanged) textEdit.cursorPosition = wasAtEnd ? plain.length : Math.min(cursorPos, plain.length)
        root._syncingFromModel = false
    }

    function linkInfoAt(pos) {
        return InlineRichText.linkAt(root.inlineRuns || [], pos)
    }

    function liveLinkAtPoint(x, y) {
        const index = LinkInteraction.charIndexAt(textEdit, x, y)
        const link = index >= 0 ? root.linkInfoAt(index) : null
        return LinkInteraction.containsIndex(link, index) ? link : null
    }

    function renderedLinkAtPoint(x, y) {
        const href = rendered.linkAt(x, y) || ""
        if (href === "") return null
        const run = LinkInteraction.nearestLinkRun(root.inlineRuns, href, rendered.positionAt(x, y))
        return run || { start: -1, end: -1, href: href }
    }

    function trackLinkHover(link, point) {
        if (root._mobilePlatform || !link || link.start < 0) {
            linkToolTip.clear()
            return
        }
        linkToolTip.track(link.href + "@" + link.start, Qt.point(point.x, point.y))
    }

    function editLinkFromPointer(link) {
        linkToolTip.clear()
        root.ensureTextControl().forceActiveFocus()
        if (link && link.start >= 0) root.editLinkAt(link.start)
    }

    function isExternalHttpLink(link) {
        return link && (link.indexOf("http://") === 0 || link.indexOf("https://") === 0)
    }

    function activateLink(link) {
        if (!root.editor || !link || !link.href) return false
        if (link.href.indexOf("zinc://date/") === 0 && "openDatePage" in root.editor) {
            root.editor.openDatePage(link.href.substring("zinc://date/".length))
            return true
        }
        if (link.href.indexOf("zinc://page/") === 0) {
            root.editor.navigateToPage(link.href.substring("zinc://page/".length))
            return true
        }
        if (isExternalHttpLink(link.href) && "externalLinkRequested" in root.editor) {
            root.editor.externalLinkRequested(link.href)
            return true
        }
        return false
    }

    function applyEditorState(result) {
        if (!result || !("text" in result)) return false
        const nextText = result.text || ""
        const nextRuns = result.runs || []
        root.ensureTextControl()
        root._syncingFromModel = true
        textEdit.text = nextText
        root.inlineRuns = nextRuns
        root._lastPlainText = nextText
        const markup = InlineRichText.serialize(nextText, nextRuns)
        root._lastAppliedMarkup = markup
        root._syncingFromModel = false
        root.contentEdited(markup)
        scheduleLater(() => {
            textEdit.forceActiveFocus()
            if ("selectionStart" in result && "selectionEnd" in result) {
                textEdit.select(result.selectionStart, result.selectionEnd)
            }
            if ("cursorPosition" in result) {
                textEdit.cursorPosition = result.cursorPosition
            }
        })
        return true
    }

    function editLinkAt(pos) {
        root.ensureTextControl()
        const result = InlineRichText.replaceLinkWithMarkdown(textEdit.text || "", root.inlineRuns || [], pos)
        if (!applyEditorState(result)) return false
        if (result.selectionEnd > result.selectionStart) {
            root._expandedLinkStart = result.selectionStart
            root._expandedLinkSuffix = result.text.length - result.selectionEnd
        }
        return true
    }

    function _expandedLinkEnd() {
        return textEdit.text.length - root._expandedLinkSuffix
    }

    // Turns link markdown expanded by editLinkAt back into a link; leaves plain text if it no longer parses.
    function collapseExpandedLink(cursorPos) {
        if (root._expandedLinkStart < 0 || !textEdit) return false
        const start = root._expandedLinkStart
        const end = root._expandedLinkEnd()
        root._expandedLinkStart = -1
        root._expandedLinkSuffix = -1
        const text = textEdit.text || ""
        const found = end > start ? LinkInteraction.findMarkdownLink(text.substring(start, end)) : null
        if (!found) return false
        const linkStart = start + found.start
        const linkEnd = start + found.end
        const removed = (linkEnd - linkStart) - found.label.length
        const result = InlineRichText.insertLink(text, root.inlineRuns || [], linkStart, linkEnd, found.label, found.href)
        root._syncingFromModel = true
        textEdit.text = result.text
        root.inlineRuns = result.runs || []
        root._lastPlainText = result.text
        const markup = InlineRichText.serialize(result.text, root.inlineRuns)
        root._lastAppliedMarkup = markup
        textEdit.cursorPosition = cursorPos <= linkStart ? cursorPos
                                : cursorPos >= linkEnd ? cursorPos - removed
                                : linkStart + found.label.length
        root._syncingFromModel = false
        root.contentEdited(markup)
        return true
    }

    Connections {
        target: DataStore
        function onPageTitlesChanged() {
            root._lastAppliedMarkup = ""
            root._syncFromMarkup()
        }
    }

    onContentChanged: _syncFromMarkup()
    Component.onCompleted: _syncFromMarkup()
    
    TextEdit {
        id: rendered
        objectName: "renderedBlockText"

        anchors.fill: parent
        anchors.margins: ThemeManager.spacingSmall

        textFormat: Text.RichText
        text: root.htmlForRender()
        color: ThemeManager.text
        font.family: ThemeManager.fontFamily
        font.pixelSize: ThemeManager.fontSizeNormal
        wrapMode: TextEdit.Wrap
        readOnly: true
        selectByMouse: false
        visible: root.showRendered

        SpellCheckHighlighter {
            document: rendered.textDocument
            spellCheckEnabled: GeneralPreferences.spellCheckEnabled && PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
            spellingColor: ThemeManager.danger
        }

        MouseArea {
            id: renderedMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: overLink ? Qt.PointingHandCursor : Qt.IBeamCursor

            property bool overLink: false

            function updateHover(mouse) {
                const link = root.renderedLinkAtPoint(mouse.x, mouse.y)
                renderedMouse.overLink = !root._mobilePlatform && !!link
                root.trackLinkHover(link, rendered.mapToItem(root, mouse.x, mouse.y))
            }

            onClicked: function(mouse) {
                if (!root.editor) return
                linkToolTip.clear()
                const href = rendered.linkAt(mouse.x, mouse.y) || ""
                // A date opens its day page; Ctrl+click edits the date.
                if (href.indexOf("zinc://date/") === 0 && (mouse.modifiers & Qt.ControlModifier) && "openDateEditor" in root.editor) {
                    root.editor.openDateEditor(root.blockIndex, href.substring("zinc://date/".length))
                    return
                }
                if (!root._mobilePlatform && href !== "" && (mouse.modifiers & Qt.ControlModifier)) {
                    root.editLinkFromPointer(root.renderedLinkAtPoint(mouse.x, mouse.y))
                    return
                }
                if (root.activateLink({ href: href })) return
                TextPosition.focusAtPoint(root.ensureTextControl(), rendered, mouse.x, mouse.y)
            }

            pressAndHoldInterval: 900
            onPressAndHold: function(mouse) {
                if (!root._mobilePlatform || !rendered.linkAt(mouse.x, mouse.y)) {
                    mouse.accepted = false
                    return
                }
                const pos = rendered.positionAt(mouse.x, mouse.y)
                root.ensureTextControl().forceActiveFocus()
                textEdit.deselect()
                textEdit.cursorPosition = pos
            }

            onPositionChanged: function(mouse) {
                updateHover(mouse)
            }


            onExited: {
                renderedMouse.overLink = false
                linkToolTip.clear()
            }
        }
    }

    // Unfocused blocks show `rendered`; the editable TextEdit is built the first time the
    // block is focused, selected or edited (ensureTextControl()) and kept from then on.
    Loader {
        id: textEditLoader
        anchors.fill: parent
        anchors.margins: ThemeManager.spacingSmall
        active: root.editableNeeded
        sourceComponent: TextEdit {
            id: textEdit
            objectName: "editableBlockText"

            text: root._lastPlainText
            color: ThemeManager.text
            font.family: ThemeManager.fontFamily
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            persistentSelection: true
            visible: !root.showRendered
            Keys.priority: Keys.BeforeItem

            SpellCheckHighlighter {
                spellCheckEnabled: GeneralPreferences.spellCheckEnabled && PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
                spellingColor: ThemeManager.danger
                document: textEdit.textDocument
                runs: root.inlineRuns
            }

            TapHandler {
                enabled: !root._mobilePlatform
                acceptedButtons: Qt.RightButton
                onTapped: function(eventPoint) {
                    root.openContextMenuAt(eventPoint.position.x, eventPoint.position.y)
                }
            }

            HoverHandler {
                id: liveLinkHover
                enabled: !root._mobilePlatform
                property bool overLink: false
                cursorShape: overLink ? Qt.PointingHandCursor : Qt.IBeamCursor
                onPointChanged: {
                    if (!hovered) return
                    const link = root.liveLinkAtPoint(point.position.x, point.position.y)
                    overLink = !!link
                    root.trackLinkHover(link, textEdit.mapToItem(root, point.position.x, point.position.y))
                }
                onHoveredChanged: {
                    if (hovered) return
                    overLink = false
                    linkToolTip.clear()
                }
            }

            // Desktop: click follows a link, Ctrl/Cmd+click swaps it for its raw markdown.
            TapHandler {
                enabled: !root._mobilePlatform
                acceptedButtons: Qt.LeftButton
                acceptedModifiers: Qt.NoModifier
                onTapped: function(eventPoint) {
                    const link = root.liveLinkAtPoint(eventPoint.position.x, eventPoint.position.y)
                    if (!link) return
                    linkToolTip.clear()
                    root.activateLink(link)
                }
            }

            TapHandler {
                enabled: !root._mobilePlatform
                acceptedButtons: Qt.LeftButton
                acceptedModifiers: Qt.ControlModifier
                onTapped: function(eventPoint) {
                    const link = root.liveLinkAtPoint(eventPoint.position.x, eventPoint.position.y)
                    if (link) root.editLinkFromPointer(link)
                }
            }

            TapHandler {
                enabled: root._mobilePlatform
                acceptedButtons: Qt.LeftButton
                longPressThreshold: 0.9
                onTapped: function(eventPoint) {
                    const pos = textEdit.positionAt(eventPoint.position.x, eventPoint.position.y)
                    root.activateLink(root.linkInfoAt(pos))
                }
                onLongPressed: {
                    const pos = textEdit.positionAt(point.position.x, point.position.y)
                    if (root.linkInfoAt(pos).href) {
                        textEdit.forceActiveFocus()
                        textEdit.deselect()
                        textEdit.cursorPosition = pos
                    } else {
                        root.openContextMenuAt(point.position.x, point.position.y)
                    }
                }
            }

            // Placeholder
            Text {
                anchors.fill: parent
                text: qsTr("Type '/' for commands...")
                color: ThemeManager.textPlaceholder
                font: parent.font
                visible: parent.text.length === 0 && !parent.activeFocus
            }

            onTextChanged: {
                if (root._syncingFromModel) return
                const before = root._lastPlainText
                const after = text
                if (before !== after) {
                    const reconciled = InlineRichText.reconcileTextChange(before,
                                                                         after,
                                                                         root.inlineRuns || [],
                                                                         root.typingAttrs || ({}),
                                                                         cursorPosition)
                    root.inlineRuns = reconciled && ("runs" in reconciled) ? (reconciled.runs || []) : (root.inlineRuns || [])
                    root.typingAttrs = reconciled && ("typingAttrs" in reconciled) ? (reconciled.typingAttrs || ({})) : (root.typingAttrs || ({}))
                    root._lastPlainText = after
                    const markup = InlineRichText.serialize(after, root.inlineRuns || [])
                    root._lastAppliedMarkup = markup
                    root.contentEdited(markup)
                }
                root.maybeConvertTaskMarker()
            }

            onActiveFocusChanged: {
                if (activeFocus) {
                    root.blockFocused()
                } else {
                    root.collapseExpandedLink(cursorPosition)
                }
            }

            onCursorPositionChanged: {
                if (root._expandedLinkStart >= 0 && !root._syncingFromModel &&
                    (cursorPosition < root._expandedLinkStart || cursorPosition > root._expandedLinkEnd())) {
                    root.collapseExpandedLink(cursorPosition)
                }
                if (root._syncingFromModel) return
                root.typingAttrs = InlineRichText.attrsAt(root.inlineRuns || [], cursorPosition)
            }
            Keys.onReturnPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                if (event.modifiers & Qt.ControlModifier) {
                    event.accepted = root.activateLink(root.linkInfoAt(cursorPosition))
                    return
                }
                if (event.modifiers & Qt.ShiftModifier) {
                    // Shift+Enter: insert newline
                    event.accepted = false
                } else {
                    event.accepted = true
                    root.enterPressed()
                }
            }

            Keys.onPressed: function(event) {
                if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                    event.accepted = true
                    return
                }
                if (event.key === Qt.Key_Escape && root._expandedLinkStart >= 0) {
                    root.collapseExpandedLink(root._expandedLinkEnd())
                    event.accepted = true
                    return
                }
                if ((event.modifiers & Qt.ShiftModifier) && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                    if (root.editor && root.editor.handleEditorKeyEvent && root.editor.handleEditorKeyEvent(event)) {
                        event.accepted = true
                    }
                    return
                }
                if ((event.modifiers & Qt.ControlModifier) &&
                    (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                    event.accepted = root.activateLink(root.linkInfoAt(cursorPosition))
                    return
                }
                if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_E) {
                    event.accepted = root.editLinkAt(cursorPosition)
                    return
                }
                if (root.editor && root.editor.handleEditorKeyEvent && root.editor.handleEditorKeyEvent(event)) {
                    return
                }
                if (event.text === "[") {
                    root.taskMarkerStartPos = cursorPosition
                    root.taskMarkerKeystrokes = 0
                }
                if (root.taskMarkerStartPos >= 0 && event.text && event.text.length > 0) {
                    root.taskMarkerKeystrokes += 1
                }
                if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_C && root.multiBlockSelectionActive && root.editor) {
                    event.accepted = true
                    root.editor.copyCrossBlockSelectionToClipboard()
                } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_V && root.editor) {
                    if (root.editor.pasteFromClipboard(root.blockIndex)) {
                        event.accepted = true
                    }
                } else if (event.modifiers === 0 && root.editor && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                    const nav = root.editor.adjacentBlockNavigation(root.blockIndex, event.key, cursorPosition, text.length)
                    if (nav && nav.handled) {
                        event.accepted = true
                        root.editor.focusBlockAt(nav.targetIndex, nav.targetPos)
                    }
                } else if (event.key === Qt.Key_Backspace && text.length === 0) {
                    event.accepted = true
                    root.backspaceOnEmpty()
                } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                    event.accepted = true
                    if (event.key === Qt.Key_Backtab || (event.modifiers & Qt.ShiftModifier)) {
                        if (root.outdentCurrentListLine()) return
                        root.outdentRequested()
                    } else {
                        if (root.indentCurrentListLine()) return
                        root.indentRequested()
                    }
                } else if (event.modifiers & Qt.AltModifier) {
                    if (event.key === Qt.Key_Up) {
                        event.accepted = true
                        root.moveUpRequested()
                    } else if (event.key === Qt.Key_Down) {
                        event.accepted = true
                        root.moveDownRequested()
                    }
                }
            }
        }
    }

    property int taskMarkerStartPos: -1
    property int taskMarkerKeystrokes: 0
    property bool taskMarkerConverting: false

    LinkHoverToolTip {
        id: linkToolTip
        objectName: "linkHoverToolTip"
        host: root
    }

    // Built on first use: most blocks never open it.
    LazyPopup {
        id: linkContextMenu
        parentItem: root
        component: Component {
            Menu {
                MenuItem {
                    text: qsTr("Follow link")
                    enabled: root.currentLinkHref !== ""
                    onTriggered: root.activateLink({ href: root.currentLinkHref })
                }

                MenuItem {
                    text: qsTr("Edit link")
                    enabled: root.currentLinkHref !== ""
                    onTriggered: root.editLinkAt(textEdit.cursorPosition)
                }
            }
        }
    }

    function maybeConvertTaskMarker() {
        if (taskMarkerConverting) return
        if (taskMarkerStartPos < 0) return
        if (taskMarkerKeystrokes > 10) {
            taskMarkerStartPos = -1
            taskMarkerKeystrokes = 0
            return
        }
        const pos = textEdit.cursorPosition
        if (pos - taskMarkerStartPos !== 3) return
        const snippet = textEdit.text.substring(taskMarkerStartPos, taskMarkerStartPos + 3)
        const m = snippet.match(/^\\[(\\s|x|X)\\]$/)
        if (!m) return
        const glyph = (m[1] === "x" || m[1] === "X") ? "☑" : "☐"
        taskMarkerConverting = true
        textEdit.remove(taskMarkerStartPos, 3)
        textEdit.insert(taskMarkerStartPos, glyph)
        textEdit.cursorPosition = taskMarkerStartPos + 1
        taskMarkerConverting = false
        taskMarkerStartPos = -1
        taskMarkerKeystrokes = 0
    }

    Timer {
        id: selectionDelayTimer
        interval: (AndroidUtils.isAndroid() && root.editor) ? root.editor.blockSelectDelayMs : 0
        repeat: false
        onTriggered: {
            if (!selectionDrag.active || !root.editor) return
            selectionDrag.selectionArmed = true
            const p = root.mapToItem(root.editor, selectionDrag.centroid.pressPosition.x, selectionDrag.centroid.pressPosition.y)
            root.editor.startCrossBlockSelection(p)
        }
    }

    DragHandler {
        id: selectionDrag
        target: null
        acceptedButtons: Qt.LeftButton
        grabPermissions: (AndroidUtils.isAndroid() && root.editor && root.editor.blockSelectDelayMs > 0)
            ? PointerHandler.ApprovesTakeOverByAnything
            : PointerHandler.CanTakeOverFromAnything

        property bool selectionArmed: false

        onActiveChanged: {
            if (!root.editor) return
            if (active) {
                selectionArmed = !(AndroidUtils.isAndroid() && root.editor.blockSelectDelayMs > 0)
                if (selectionArmed) {
                    const p = root.mapToItem(root.editor, centroid.pressPosition.x, centroid.pressPosition.y)
                    root.editor.startCrossBlockSelection(p)
                } else {
                    selectionDelayTimer.restart()
                }
            } else {
                selectionDelayTimer.stop()
                if (selectionArmed) {
                    root.editor.endCrossBlockSelection()
                }
                selectionArmed = false
            }
        }

        onTranslationChanged: {
            if (!active || !root.editor || !selectionArmed) return
            const p = root.mapToItem(root.editor, centroid.position.x, centroid.position.y)
            root.editor.updateCrossBlockSelection(p)
        }
    }

    readonly property Item textControl: textEdit
    property var remoteCursorTextControl: root.showRendered ? rendered : textEdit
}
