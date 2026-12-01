import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "TextPosition.js" as TextPosition
import "blocks/ImeGuard.js" as ImeGuard
import "blocks/InputTriggers.js" as InputTriggers
import "blocks/Calendar.js" as Calendar
import "Placeholders.js" as Placeholders

Item {
    id: root

    property string cursorTabId: ""
    property var cursorStates: ({})
    property string loadedCursorKey: ""

    Connections {
        target: root
        function onCursorMoved(blockIndex, cursorPos) {
            if (root.loadedCursorKey === JSON.stringify([root.cursorTabId, root.pageId, "markdown"])) {
                root.cursorStates[root.loadedCursorKey] = {
                    title: titleInput.activeFocus,
                    pos: titleInput.activeFocus ? titleInput.cursorPosition : editor.cursorPosition
                }
            }
        }
    }

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    property bool debugSearchUi: Qt.application.arguments.indexOf("--debug-search-ui") !== -1
    property bool debugSyncUi: Qt.application.arguments.indexOf("--debug-sync-ui") !== -1
        || (typeof debugSyncUiEnabled !== "undefined" && debugSyncUiEnabled)

    property string pageTitle: ""
    property string pageIcon: "📄"
    property string pageCreatedAt: ""
    property string pageUpdatedAt: ""
    property string pageId: ""
    // Markdown files under Files: the title is the file name and cannot be edited here.
    readonly property bool isFilePage: !!DataStore && pageId !== "" && DataStore.isFilePageId(pageId)
    property bool readOnly: false
    property bool fullWidth: false
    // Line numbers and the drag gutter live inside the text area, so full width needs no side gutter.
    readonly property int fullWidthHorizontalGutter: 0
    property var availablePages: []
    property bool showRemoteCursor: false
    property var remoteCursors: []

    signal contentSaved(string pageId)
    signal titleEdited(string newTitle)
    signal titleEditingFinished(string pageId, string newTitle)
    signal pageIconSelected(string pageId, string icon)
    signal navigateToPage(string targetPageId)
    // Main's WorkspaceFilesPane: pickers and confirmations for the File/Folder slash commands.
    property var filesController: null
    signal cursorMoved(int blockIndex, int cursorPos)
    // Extensions > Manage Extensions… in a context menu: Main opens Settings > Extensions.
    signal extensionSettingsRequested()

    // Extension commands (src/ui/ExtensionCommandController): the target is captured when a menu
    // opens, before it takes focus; a result is applied only if the page, the content load and
    // the selected text are still the same.
    // The installed-extensions registry; tests inject their own.
    property var extensionRegistry: ExtensionRegistry
    property var extensionContextTarget: null
    property int extensionGeneration: 0
    readonly property alias extensionCommands: extCommands

    Connections {
        target: root
        function onLoadingContentChanged() { if (root.loadingContent) root.extensionGeneration++ }
    }

    ExtensionCommandController {
        id: extCommands
        registry: root.extensionRegistry
        onReplaceReady: function(target, text, command) { root.applyExtensionReplace(target, text, command) }
    }

    ExtensionCommandNotice {
        controller: extCommands
        onRerunRequested: function(packageId, commandId) { root.runExtensionCommand(packageId, commandId) }
    }

    ExtensionDialog {
        controller: extCommands
    }

    // The application API's view of this editor (src/ui/application/EditorDocumentBridge): registered
    // for the page loaded here, so API reads and edits go through this editor and never around it.
    EditorDocumentBridge {
        id: docBridge
        host: root
        kind: "markdown"
        textDocument: editor.textDocument
    }
    // Handle of block `ordinal` of the current text (valid for exactly this text state).
    function documentHandleForOrdinal(ordinal) { return docBridge.handleForOrdinal(ordinal) }
    // Text of the editor, read by the bridge (the exact snapshot an API edit is planned against).
    function liveText() { return editor.text || "" }
    function documentCaretState() {
        return { cursor: editor.cursorPosition, start: editor.selectionStart, end: editor.selectionEnd }
    }
    // An API edit inserted text at the caret: put the caret (and selection) back, without taking focus.
    function restoreDocumentCaret(state) {
        if (!state) return
        const len = (editor.text || "").length
        if (state.start !== state.end) {
            if (editor.selectionStart !== state.start || editor.selectionEnd !== state.end)
                editor.select(Math.min(state.start, len), Math.min(state.end, len))
        } else if (editor.cursorPosition !== state.cursor) {
            editor.cursorPosition = Math.min(state.cursor, len)
        }
    }
    // A clean editor that is behind storage (a hidden one that has not merged a change) catches up.
    function syncFromStorage() {
        if (dirty || pageId === "") return
        loadFromStorage()
    }

    function captureExtensionTarget() {
        const start = Math.min(editor.selectionStart, editor.selectionEnd)
        const end = Math.max(editor.selectionStart, editor.selectionEnd)
        return {
            pageId: root.pageId,
            anchorId: "",
            text: editor.text.substring(start, end),
            start: start,
            end: end,
            editable: !root.readOnly && !root.isFilePage && root.pageId !== "",
            generation: root.extensionGeneration
        }
    }

    function liveExtensionTarget(captured) {
        return {
            pageId: root.pageId,
            anchorId: "",
            textAtRange: editor.text.substring(captured.start, captured.end),
            selectionStart: Math.min(editor.selectionStart, editor.selectionEnd),
            editable: !root.readOnly && !root.isFilePage && root.pageId !== "",
            generation: root.extensionGeneration
        }
    }

    // `target` was captured when the menu opened; without one the current selection is used.
    function runExtensionCommand(packageId, commandId, target) {
        return extCommands.run(packageId, commandId, target || root.captureExtensionTarget())
    }

    function applyExtensionReplace(target, text, command) {
        const reason = extCommands.verifyTarget(target, root.liveExtensionTarget(target))
        if (reason !== "") {
            extCommands.rejectReplace(command, reason)
            return false
        }
        // One edit in the text area's own undo stack; its change handlers do the dirty/save work.
        if (!extCommands.replaceRange(editor.textDocument, target.start, target.end, target.text, text)) {
            extCommands.rejectReplace(command, "selection-changed")
            return false
        }
        editor.cursorPosition = target.start + text.length
        return true
    }

    Connections {
        target: root
        function onPageIdChanged() { extCommands.cancelAll() }
    }

    property var blockSpans: []
    property int draggingBlockIndex: -1
    property int dragTargetIndex: -1

    property bool dirty: false
    property bool loadingContent: false
    property string lastSavedMarkdown: ""
    property double lastLocalEditMs: 0
    property var pendingDateInsertSpan: null
    property string titleEditingPageId: ""
    property string titleEditingOriginalTitle: ""
    property int bodyWordCount: 0
    property int bodyCharacterCount: 0
    readonly property int bodyBlockCount: blockSpans.length
    readonly property bool editorStatsVisible: EditorPreferences.showBlockCount
        || EditorPreferences.showWordCount
        || EditorPreferences.showCharacterCount
        || EditorPreferences.showCreatedDateTime
        || EditorPreferences.showUpdatedDateTime

    function remoteTitleCursorPos() {
        if (!remoteCursors || remoteCursors.length === 0 || !pageId || pageId === "") return -1
        for (let i = 0; i < remoteCursors.length; i++) {
            const c = remoteCursors[i] || {}
            if ((c.pageId || "") !== pageId) continue
            const block = c.blockIndex === undefined ? -1 : c.blockIndex
            const pos = c.cursorPos === undefined ? -1 : c.cursorPos
            if (block < 0 && pos >= 0) return pos
        }
        return -1
    }

    function pad2(n) {
        const s = "" + n
        return s.length === 1 ? "0" + s : s
    }

    function formatLocalDate(d) {
        return d.getFullYear() + "-" + pad2(d.getMonth() + 1) + "-" + pad2(d.getDate())
    }

    function formatLocalDateTime(d) {
        return formatLocalDate(d) + " " + pad2(d.getHours()) + ":" + pad2(d.getMinutes())
    }

    function parseLocalDateOrDateTime(s) {
        const raw = (s || "").trim().replace("T", " ")
        const parts = raw.split(" ")
        const datePart = parts[0] || ""
        const m = datePart.match(/^(\\d{4})-(\\d{2})-(\\d{2})$/)
        if (!m) return null
        const y = parseInt(m[1], 10)
        const mo = parseInt(m[2], 10) - 1
        const d = parseInt(m[3], 10)
        let h = 0
        let min = 0
        if (parts.length > 1) {
            const tm = (parts[1] || "").match(/^(\\d{2}):(\\d{2})/)
            if (tm) {
                h = parseInt(tm[1], 10)
                min = parseInt(tm[2], 10)
            }
        }
        return new Date(y, mo, d, h, min)
    }

    function formatPageTimestamp(value) {
        const raw = (value || "").trim()
        if (raw === "") return ""
        const parsed = parseLocalDateOrDateTime(raw)
        if (!parsed) return raw
        return formatLocalDateTime(parsed)
    }

    function shouldUpdateEditorStats() {
        return visible && pageId !== "" && (EditorPreferences.showWordCount || EditorPreferences.showCharacterCount)
    }

    function countWords(text) {
        // Japanese and Chinese have no spaces between words; TextAnalysis counts them per character.
        return TextAnalysis.wordCount(text)
    }

    function scheduleEditorStatsUpdate() {
        if (!shouldUpdateEditorStats()) return
        editorStatsTimer.restart()
    }

    function updateEditorStats() {
        if (!shouldUpdateEditorStats()) return
        const text = editor.text || ""
        if (EditorPreferences.showCharacterCount) bodyCharacterCount = text.length
        if (EditorPreferences.showWordCount) bodyWordCount = countWords(text)
    }

    // A block's text without its leading markdown markers, for converting it to another block type.
    // A slash command still being typed leaves nothing.
    function stripBlockMarkers(raw) {
        const content = (raw || "").trim()
        if (InputTriggers.normalize(content).startsWith("/")) return ""
        if (content.startsWith("#")) return content.replace(/^#{1,3}\s+/, "")
        if (content.startsWith("- [ ] ") || content.startsWith("- [x] ")) return content.substring(6)
        if (content.startsWith("- ")) return content.substring(2)
        if (content.startsWith("> ")) return content.split("\n").map(l => l.startsWith("> ") ? l.substring(2) : l).join("\n")
        return content
    }

    function atNowShortcutRange(text, cursorPos) {
        // Full-width ＠ｎｏｗ and the ideographic space count; positions match the original text.
        const s = InputTriggers.normalize(text || "")
        const pos = Math.max(0, Math.min(cursorPos === undefined ? s.length : cursorPos, s.length))
        if (pos < 5 || s[pos - 1] !== " ") return null
        const tokenEnd = pos - 1
        const tokenStart = tokenEnd - 4
        if (tokenStart < 0 || s.substring(tokenStart, tokenEnd) !== "@now") return null
        if (tokenStart > 0) {
            const prev = s[tokenStart - 1]
            if (prev !== " " && prev !== "\n" && prev !== "\t") return null
        }
        return { start: tokenStart, end: tokenEnd }
    }

    function expandAtNowShortcut(cursorPos) {
        const range = atNowShortcutRange(editor.text || "", cursorPos)
        if (range === null) return false
        const replacement = formatLocalDateTime(new Date())
        replaceRange(range.start, range.end, replacement, range.start + replacement.length + 1)
        return true
    }

    function loadPage(id) {
        if (root.debugSearchUi) {
            console.log("SEARCHUI: MarkdownEditor.loadPage id=", id, "current=", pageId)
        }
        if (pageId && pageId !== "" && pageId !== id && !flushIfDirty()) return false
        loadedCursorKey = ""
        // Register with the application API before storage is read (new registration: older block handles expire).
        docBridge.beginLoad(id)
        pageId = id
        loadFromStorage()
        docBridge.endLoad()
        loadedCursorKey = JSON.stringify([cursorTabId, id, "markdown"])
        if (visible && enabled && cursorStates[loadedCursorKey]) scheduleLater(() => root.focusContent())
        scheduleEditorStatsUpdate()
    }
    
    function clearPage() {
        docBridge.unregister()
        loadedCursorKey = ""
        pageId = ""
        loadingContent = true
        editor.text = ""
        loadingContent = false
        dirty = false
        blockSpans = []
        bodyWordCount = 0
        bodyCharacterCount = 0
        parseTimer.stop()
        saveTimer.stop()
    }

    function stripHeaderIfPresent(markdown) {
        const header = "<!-- zinc-blocks v1 -->"
        let text = markdown || ""
        const lines = text.split("\n")
        for (let i = 0; i < lines.length; i++) {
            if (lines[i].trim() === "") continue
            if (lines[i].trim() === header) {
                lines.splice(i, 1)
                if (i < lines.length && lines[i].trim() === "") lines.splice(i, 1)
                return lines.join("\n")
            }
            break
        }
        return text
    }

    function loadFromStorage() {
        docBridge.bumpEpoch()
        loadingContent = true
        try {
            const markdown = DataStore ? DataStore.getPageContentMarkdown(pageId) : ""
            lastSavedMarkdown = markdown || ""
            editor.text = stripHeaderIfPresent(markdown || "")
            parseTimer.restart()
            scheduleEditorStatsUpdate()
        } catch (e) {
            console.log("MarkdownEditor: Error loading blocks:", e)
            editor.text = ""
        }
        loadingContent = false
    }

    Connections {
        target: DataStore
        function onPageContentChanged(id) {
            if (id !== root.pageId || !root.visible || root.dirty) return
            if (DataStore.getPageContentMarkdown(id) === root.lastSavedMarkdown) return
            const pos = editor.cursorPosition
            root.loadFromStorage()
            editor.cursorPosition = Math.min(pos, editor.text.length)
        }
    }

    function ensureEditorPadding() {
        editor.leftPadding = ThemeManager.spacingSmall
        editor.rightPadding = ThemeManager.spacingMedium
        editor.topPadding = ThemeManager.spacingMedium
        editor.bottomPadding = ThemeManager.spacingMedium
    }

    function flushIfDirty() {
        return !dirty || saveBlocks()
    }

    function saveBlocks() {
        saveTimer.stop()
        if (readOnly || !pageId || pageId === "") return false
        try {
            if (EditorPreferences.showCharacterCount) bodyCharacterCount = (editor.text || "").length
            if (EditorPreferences.showWordCount) bodyWordCount = countWords(editor.text || "")
            const markdown = editor.text || ""
            if (!DataStore || !DataStore.savePageContentMarkdown(pageId, markdown)) return false
            lastSavedMarkdown = markdown
            dirty = false
            contentSaved(pageId)
            return true
        } catch (e) {
            console.log("MarkdownEditor: Error saving blocks:", e)
            return false
        }
    }

    function focusContentAt(pos) {
        if (readOnly) return
        editor.forceActiveFocus()
        const p = pos === undefined ? 0 : Math.max(0, Math.min(pos, (editor.text || "").length))
        editor.cursorPosition = p
    }

    function focusTitleAtEnd() {
        titleInput.forceActiveFocus()
        titleInput.cursorPosition = titleInput.text.length
    }

    function focusContent(contentOnly) {
        const state = cursorStates[loadedCursorKey]
        const target = state && state.title && !contentOnly ? titleInput : editor
        if (target && target.selectionStart !== target.selectionEnd) {
            target.forceActiveFocus()
            return
        }
        if (!contentOnly && state && state.title) {
            titleInput.forceActiveFocus()
            titleInput.cursorPosition = Math.min(state.pos, titleInput.text.length)
            return
        }
        focusContentAt(state && !state.title ? state.pos : 0)
    }

    function focusSearchResult(blockIndex) {
        if (blockIndex === undefined || blockIndex < 0) {
            focusContentAt(0)
            return
        }
        parseTimer.restart()
        scheduleLater(function() {
            const spans = blockSpans || []
            if (spans.length === 0) {
                focusContentAt(0)
                return
            }
            const idx = Math.max(0, Math.min(blockIndex, spans.length - 1))
            const span = spans[idx] || null
            const start = span && span.start !== undefined ? span.start : 0
            focusContentAt(start)
        })
    }

    Timer {
        id: saveTimer
        interval: 750
        onTriggered: saveBlocks()
    }

    Timer {
        id: parseTimer
        interval: 120
        repeat: false
        onTriggered: root.parseMarkdownForCursorSync()
    }

    Timer {
        id: editorStatsTimer
        interval: 250
        repeat: false
        onTriggered: root.updateEditorStats()
    }

    Connections {
        target: EditorPreferences

        function onShowWordCountChanged() {
            root.scheduleEditorStatsUpdate()
        }

        function onShowCharacterCountChanged() {
            root.scheduleEditorStatsUpdate()
        }
    }

    function scheduleAutosave() {
        if (readOnly || loadingContent || editor.text === stripHeaderIfPresent(lastSavedMarkdown)) return
        dirty = true
        lastLocalEditMs = Date.now()
        saveTimer.restart()
        parseTimer.restart()
        scheduleEditorStatsUpdate()
    }

    function parseMarkdownForCursorSync() {
        try {
            blockSpans = MarkdownBlocks.parseWithSpans(editor.text || "")
        } catch (e) {
            blockSpans = []
        }
        return true
    }

    function textItem() {
        return editor && editor.contentItem ? editor.contentItem : null
    }

    function blockTopY(blockIndex) {
        const t = textItem()
        if (!t) return 0
        if (blockIndex < 0 || blockIndex >= blockSpans.length) return 0
        const start = blockSpans[blockIndex].start || 0
        const r = t.positionToRectangle(start)
        const p = t.mapToItem(gutter, 0, r.y)
        return p.y
    }

    function blockIndexAtY(y) {
        if (!blockSpans || blockSpans.length === 0) return -1
        let best = 0
        let bestDist = 1e9
        for (let i = 0; i < blockSpans.length; i++) {
            const dy = Math.abs(blockTopY(i) - y)
            if (dy < bestDist) {
                bestDist = dy
                best = i
            }
        }
        return best
    }

    function replaceRange(start, end, replacement, cursorAfter) {
        const s = Math.max(0, start)
        const e = Math.max(s, end)
        const before = editor.text.substring(0, s)
        const after = editor.text.substring(e)
        editor.text = before + replacement + after
        if (cursorAfter !== undefined) {
            editor.cursorPosition = Math.max(0, Math.min(cursorAfter, (editor.text || "").length))
        }
        scheduleAutosave()
    }

    function toggleTodoAt(blockIndex) {
        const b = blockSpans[blockIndex]
        if (!b) return
        const raw = b.raw || ""
        let out = raw
        if (raw.indexOf("- [x]") >= 0 || raw.indexOf("- [X]") >= 0) {
            out = raw.replace("- [x]", "- [ ]").replace("- [X]", "- [ ]")
        } else if (raw.indexOf("- [ ]") >= 0) {
            out = raw.replace("- [ ]", "- [x]")
        }
        replaceRange(b.start, b.end, out)
    }

    function currentBlockIndex() {
        // A TextArea has no contentItem; it is itself the text item.
        const t = textItem() || editor
        if (!t) return -1
        const pos = t.cursorPosition
        for (let i = 0; i < blockSpans.length; i++) {
            const b = blockSpans[i]
            if (pos >= b.start && pos <= b.end) return i
        }
        return -1
    }

    function renderedCursorPosForMarkdownSpan(span, absoluteCursorPos) {
        if (!span) return -1
        const raw = span.raw || ""
        const content = span.content || ""
        const rawPos = Math.max(0, Math.min((absoluteCursorPos === undefined ? span.start : absoluteCursorPos) - (span.start || 0),
                                            raw.length))

        if (span.blockType === "todo") {
            const marker = raw.match(/^(\s*)-\s+\[[ xX]\]\s+/)
            const markerLength = marker ? marker[0].length : 0
            return Math.max(0, Math.min(rawPos - markerLength, content.length))
        }

        if (span.blockType === "heading") {
            const marker = raw.match(/^#{1,3}\s+/)
            const markerLength = marker ? marker[0].length : 0
            return Math.max(0, Math.min(rawPos - markerLength, content.length))
        }

        return Math.max(0, Math.min(rawPos, content.length))
    }

    function markdownCursorPresenceAt(markdownCursorPos) {
        if (!blockSpans || blockSpans.length === 0) {
            parseMarkdownForCursorSync()
        }
        const pos = Math.max(0, Math.min(markdownCursorPos === undefined ? 0 : markdownCursorPos,
                                         (editor.text || "").length))
        for (let i = 0; i < blockSpans.length; i++) {
            const span = blockSpans[i] || {}
            const start = span.start === undefined ? 0 : span.start
            const end = span.end === undefined ? start : span.end
            if (pos >= start && pos <= end) {
                return {
                    blockIndex: i,
                    cursorPos: renderedCursorPosForMarkdownSpan(span, pos)
                }
            }
        }
        return { blockIndex: -1, cursorPos: -1 }
    }

    function emitContentCursorMoved(markdownCursorPos) {
        const mapped = markdownCursorPresenceAt(markdownCursorPos)
        root.cursorMoved(mapped.blockIndex, mapped.cursorPos)
    }

    function currentLinePrefix() {
        const t = textItem()
        if (!t) return ""
        const pos = t.cursorPosition
        const text = editor.text
        const lineStart = text.lastIndexOf("\n", pos - 1) + 1
        return text.substring(lineStart, pos)
    }

    Flickable {
        id: flickable
        anchors.fill: parent
        anchors.bottomMargin: bottomStatsBar.visible ? bottomStatsBar.height : 0
        contentWidth: width
        contentHeight: contentColumn.height + 200
        clip: true

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        ColumnLayout {
            id: contentColumn
            width: root.fullWidth
                ? Math.max(0, parent.width - root.fullWidthHorizontalGutter * 2)
                : Math.min(ThemeManager.editorMaxWidth, parent.width - ThemeManager.spacingXXLarge * 2)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: ThemeManager.spacingMedium

            BreadcrumbTrail {
                id: breadcrumbTrail
                objectName: "markdownEditorBreadcrumbTrail"
                titleHeight: titleInput.height
                Layout.fillWidth: true
                Layout.topMargin: ThemeManager.spacingXLarge
                Layout.leftMargin: ThemeManager.spacingSmall
                Layout.rightMargin: 0
                pageId: root.pageId
                pageTitle: root.pageTitle
                availablePages: root.availablePages || []
                alignment: GeneralPreferences.breadcrumbAlignment

                onPageSelected: function(targetPageId) {
                    if (!targetPageId || targetPageId === "" || targetPageId === root.pageId) return
                    root.navigateToPage(targetPageId)
                }
            }

            Item {
                id: titleHeader
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(titleInput.height, 40)
                Layout.topMargin: breadcrumbTrail.visible ? ThemeManager.spacingSmall : ThemeManager.spacingXLarge
                Layout.bottomMargin: ThemeManager.spacingSmall
                // Full width lets the text run under the page icon, so indent the title to keep the icon on screen.
                Layout.leftMargin: ThemeManager.spacingSmall + (root.fullWidth ? pageIconButton.width : 0)
                Layout.rightMargin: ThemeManager.spacingSmall

                Item {
                    id: pageIconButton

                    width: 36
                    height: 40
                    x: -width - ThemeManager.spacingSmall
                    y: 0

                    Text {
                        anchors.centerIn: parent
                        text: root.pageIcon && root.pageIcon !== "" ? root.pageIcon : "📄"
                        font.pixelSize: 28
                    }

                    MouseArea {
                        id: iconHover
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: if (!root.isFilePage) pageIconSelector.openNear(pageIconButton)
                    }
                }

                TextEdit {
                    id: titleInput
                    objectName: "titleInput"
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    height: Math.max(ThemeManager.fontSizeH1 + ThemeManager.spacingSmall, contentHeight)

                    width: parent.width
                    anchors.verticalCenter: parent.verticalCenter

                text: Placeholders.editablePageTitle(pageTitle)
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeH1
                font.weight: Font.Bold
                readOnly: root.readOnly || root.isFilePage
                selectByMouse: !root.readOnly
                activeFocusOnPress: !root.readOnly

                Text {
                    anchors.fill: parent
                    text: Placeholders.pageTitle("")
                    color: ThemeManager.textPlaceholder
                    font: parent.font
                    visible: parent.text.length === 0 && !parent.activeFocus
                }

                Rectangle {
                    readonly property int remotePos: root.remoteTitleCursorPos()
                    visible: root.showRemoteCursor && remotePos >= 0 && !titleInput.activeFocus
                    color: ThemeManager.remoteCursor
                    width: 2
                    height: Math.max(20, titleInput.cursorRectangle.height)
                    x: TextPosition.rectangleAt(titleInput, remotePos).x
                    y: TextPosition.rectangleAt(titleInput, remotePos).y
                }

                onTextChanged: {
                    if (root.debugSyncUi) {
                        console.log("SYNCUI: MarkdownEditor titleInput textChanged pageId=", root.pageId,
                                    "text=", text,
                                    "pageTitle=", pageTitle,
                                    "willEmit=", (text !== pageTitle))
                    }
                    if (text !== Placeholders.editablePageTitle(pageTitle)) {
                        root.titleEdited(text)
                    }
                    if (activeFocus) {
                        root.cursorMoved(-1, cursorPosition)
                    }
                }

                onCursorPositionChanged: {
                    if (activeFocus) {
                        root.cursorMoved(-1, cursorPosition)
                    }
                }

                onActiveFocusChanged: {
                    if (root.debugSyncUi) {
                        console.log("SYNCUI: MarkdownEditor titleInput focusChanged pageId=", root.pageId,
                                    "activeFocus=", activeFocus,
                                    "text=", text)
                    }
                    if (activeFocus) {
                        root.titleEditingPageId = root.pageId
                        root.titleEditingOriginalTitle = text
                        root.cursorMoved(-1, cursorPosition)
                        return
                    }
                    root.cursorMoved(-1, -1)
                    const editedId = root.titleEditingPageId
                    const changed = editedId && editedId !== "" && text !== root.titleEditingOriginalTitle
                    root.titleEditingPageId = ""
                    root.titleEditingOriginalTitle = ""
                    if (changed) {
                        root.titleEditingFinished(editedId, text)
                    }
                }

                Keys.onPressed: function(event) {
                    if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                        event.accepted = true
                        return
                    }
                    if (event.key === Qt.Key_Tab || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                        event.accepted = true
                        scheduleLater(() => root.focusContent())
                        return
                    }
                }
            }
            }

            Flow {
                Layout.fillWidth: true
                Layout.leftMargin: ThemeManager.spacingSmall
                Layout.rightMargin: ThemeManager.spacingSmall
                Layout.bottomMargin: ThemeManager.spacingSmall
                spacing: ThemeManager.spacingMedium
                visible: root.editorStatsVisible && EditorPreferences.editorStatsBarLocation !== "bottom"

                Text {
                    objectName: "titleBlockCount"
                    visible: EditorPreferences.showBlockCount
                    text: qsTranslate("EditorStats", "%Ln block(s)", "", root.bodyBlockCount)
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                }

                Text {
                    visible: EditorPreferences.showWordCount
                    text: qsTranslate("EditorStats", "%Ln word(s)", "", root.bodyWordCount)
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                }

                Text {
                    visible: EditorPreferences.showCharacterCount
                    text: qsTranslate("EditorStats", "%Ln character(s)", "", root.bodyCharacterCount)
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                }

                Text {
                    visible: EditorPreferences.showCreatedDateTime && root.pageCreatedAt !== ""
                    text: qsTranslate("EditorStats", "Created %1").arg(root.formatPageTimestamp(root.pageCreatedAt))
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                }

                Text {
                    visible: EditorPreferences.showUpdatedDateTime && root.pageUpdatedAt !== ""
                    text: qsTranslate("EditorStats", "Updated %1").arg(root.formatPageTimestamp(root.pageUpdatedAt))
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                }
            }

            Item {
                id: editorWrap
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(400, root.height - titleInput.height - ThemeManager.spacingXXLarge * 2)

                TextArea {
                    id: editor
                    objectName: "markdownEditorTextArea"
                    anchors.fill: parent
                    implicitWidth: 0
                    implicitHeight: 0

                    leftPadding: EditorPreferences.showLineNumbers ? lineNumbers.width + 36 : 6

                    wrapMode: TextArea.Wrap
                    readOnly: root.readOnly
                    selectByMouse: !root.readOnly
                    activeFocusOnPress: !root.readOnly
                    persistentSelection: true
                    textFormat: TextEdit.PlainText

                    color: ThemeManager.text
                    placeholderText: qsTr("Write in Markdown...")
                    font.family: ThemeManager.monoFontFamily
                    font.pixelSize: ThemeManager.fontSizeNormal

                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: ThemeManager.surface
                        border.width: 1
                        border.color: ThemeManager.border
                    }

                    SpellCheckHighlighter {
                        document: editor.textDocument
                        spellCheckEnabled: GeneralPreferences.spellCheckEnabled && PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
                        spellingColor: ThemeManager.danger
                    }

                    function openContextMenuAt(x, y) {
                        const position = editor.positionAt(x, y)
                        if (position < editor.selectionStart || position >= editor.selectionEnd)
                            editor.cursorPosition = Math.max(0, position)
                        markdownSpellingMenu.prepare(editor, position)
                        root.extensionContextTarget = root.captureExtensionTarget()
                        markdownContextMenu.popup(x, y)
                    }

                    TapHandler {
                        enabled: PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
                        acceptedButtons: Qt.RightButton
                        onTapped: function(point) { editor.openContextMenuAt(point.position.x, point.position.y) }
                    }

                    Menu {
                        id: markdownContextMenu
                        objectName: "markdownContextMenu"
                        palette.window: ThemeManager.surface
                        palette.base: ThemeManager.surface
                        palette.windowText: ThemeManager.text
                        palette.text: ThemeManager.text
                        palette.buttonText: ThemeManager.text
                        palette.highlight: ThemeManager.surfaceHover
                        palette.highlightedText: ThemeManager.text

                        SpellCheckMenu {
                            id: markdownSpellingMenu
                            objectName: "markdownSpellingMenu"
                        }
                        MenuItem {
                            text: qsTr("Cut")
                            enabled: !editor.readOnly && editor.selectedText !== ""
                            palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
                            palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
                            onTriggered: editor.cut()
                        }
                        MenuItem {
                            text: qsTr("Copy")
                            enabled: editor.selectedText !== ""
                            palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
                            palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
                            onTriggered: editor.copy()
                        }
                        MenuItem { text: qsTr("Paste"); enabled: !editor.readOnly; onTriggered: editor.paste() }
                        MenuSeparator {}
                        MenuItem { text: qsTr("Select all"); onTriggered: editor.selectAll() }
                        MenuSeparator {
                            id: markdownExtensionsSeparator
                            visible: root.extensionRegistry.available
                            height: visible ? implicitHeight : 0
                        }
                        ExtensionContextItems {
                            menu: markdownContextMenu
                            marker: markdownExtensionsSeparator
                            registry: root.extensionRegistry
                            hasSelection: !!root.extensionContextTarget && root.extensionContextTarget.text !== ""
                            onCommandTriggered: function(packageId, commandId) {
                                root.runExtensionCommand(packageId, commandId, root.extensionContextTarget)
                            }
                        }
                        ExtensionsMenu {
                            id: markdownExtensionsMenu
                            registry: root.extensionRegistry
                            objectName: "markdownExtensionsMenu"
                            onCommandTriggered: function(packageId, commandId) {
                                root.runExtensionCommand(packageId, commandId, root.extensionContextTarget)
                            }
                            onManageRequested: root.extensionSettingsRequested()
                        }
                        onAboutToShow: markdownExtensionsMenu.syncEntryVisibility(markdownContextMenu)
                    }

                    Component.onCompleted: ensureEditorPadding()
                    onWidthChanged: ensureEditorPadding()
                    onTextChanged: scheduleAutosave()
                    onCursorPositionChanged: {
                        if (activeFocus) root.emitContentCursorMoved(cursorPosition)
                    }
                    onActiveFocusChanged: {
                        if (activeFocus) root.emitContentCursorMoved(cursorPosition)
                    }

                    Timer {
                        id: slashTimer
                        interval: 1
                        repeat: false
                        onTriggered: {
                            const rawLine = currentLinePrefix()
                            // A Japanese IME may type ／ and the ideographic space.
                            const line = InputTriggers.normalize(rawLine)
                            if (line.startsWith("/") && line.indexOf(" ") === -1) {
                                slashMenu.filterText = rawLine.substring(1)
                                const t = textItem()
                                if (t) {
                                    const r = t.cursorRectangle
                                    const p = t.mapToItem(null, r.x, r.y + r.height)
                                    slashMenu.desiredX = p.x
                                    slashMenu.desiredY = p.y
                                }
                                slashMenu.open()
                            } else {
                                slashMenu.close()
                            }
                        }
                    }

                    function currentLineRange() {
                        const t = textItem()
                        if (!t) return { start: 0, end: 0, text: "" }
                        const pos = t.cursorPosition
                        const text = editor.text
                        const start = text.lastIndexOf("\n", pos - 1) + 1
                        const endIdx = text.indexOf("\n", pos)
                        const end = endIdx >= 0 ? endIdx : text.length
                        return { start: start, end: end, text: text.substring(start, end) }
                    }

                    Keys.onPressed: function(event) {
                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                            event.accepted = true
                            return
                        }
                        if (event.key === Qt.Key_Menu || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                            markdownSpellingMenu.prepare(editor, editor.cursorPosition)
                            root.extensionContextTarget = root.captureExtensionTarget()
                            markdownContextMenu.popup(editor.cursorRectangle.x, editor.cursorRectangle.y + editor.cursorRectangle.height)
                            event.accepted = true
                            return
                        }
                        if (event.key === Qt.Key_Tab) {
                            const line = currentLineRange()
                            const m = line.text.match(/^(\\s*)(-\\s+\\[[ xX]\\]\\s+|-\\s+)(.*)$/)
                            if (!m) return
                            event.accepted = true
                            const indent = m[1] || ""
                            const marker = m[2] || ""
                            const rest = m[3] || ""
                            const t = textItem()
                            if (event.modifiers & Qt.ShiftModifier) {
                                if (indent.length >= 2) {
                                    replaceRange(line.start, line.end, indent.substring(2) + marker + rest)
                                    t.cursorPosition = Math.max(line.start, t.cursorPosition - 2)
                                }
                            } else {
                                replaceRange(line.start, line.end, "  " + indent + marker + rest)
                                t.cursorPosition = t.cursorPosition + 2
                            }
                            return
                        }

                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            const line = currentLineRange()
                            const m = line.text.match(/^(\\s*)(-\\s+\\[[ xX]\\]\\s+|-\\s+)(.*)$/)
                            if (!m) return
                            event.accepted = true
                            const indent = m[1] || ""
                            const marker = m[2] || ""
                            const rest = m[3] || ""
                            const t = textItem()
                            const cursor = t.cursorPosition
                            if (rest.trim().length === 0) {
                                replaceRange(line.start, line.end, "")
                                t.cursorPosition = line.start
                                editor.insert(t.cursorPosition, "\n")
                                t.cursorPosition = t.cursorPosition + 1
                                scheduleAutosave()
                                return
                            }
                            editor.insert(cursor, "\n" + indent + marker)
                            t.cursorPosition = cursor + 1 + indent.length + marker.length
                            scheduleAutosave()
                            return
                        }

                        if (event.text && event.text.length > 0) {
                            const typedText = event.text
                            scheduleLater(function() {
                                if (typedText === " " && root.expandAtNowShortcut(editor.cursorPosition)) {
                                    slashMenu.close()
                                    return
                                }
                                slashTimer.restart()
                            })
                        }
                    }
                }

                Item {
                    id: lineNumbers
                    objectName: "markdownLineNumbers"
                    visible: EditorPreferences.showLineNumbers
                    width: Math.max(32, String(lineStarts.length).length * ThemeManager.fontSizeNormal * 0.7)
                    x: editor.leftPadding - 28 - width
                    height: parent.height
                    clip: true
                    readonly property var lineStarts: {
                        if (!visible) return []
                        const lines = editor.text.split("\n")
                        let offset = 0
                        return lines.map(line => {
                            const start = offset
                            offset += line.length + 1
                            return start
                        })
                    }
                    Repeater {
                        model: lineNumbers.lineStarts
                        Text {
                            required property int index
                            required property int modelData
                            width: lineNumbers.width
                            text: index + 1
                            y: {
                                // Re-evaluate after wrapping or text layout changes.
                                const layout = [editor.width, editor.contentHeight, editor.text]
                                const rect = editor.positionToRectangle(modelData)
                                return editor.mapToItem(lineNumbers, 0, rect.y).y
                            }
                            color: ThemeManager.textMuted
                            font.family: ThemeManager.monoFontFamily
                            font.pixelSize: ThemeManager.fontSizeNormal
                            horizontalAlignment: Text.AlignRight
                        }
                    }
                }

                Item {
                    id: gutter
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 28
                    x: editor.leftPadding + EditorPreferences.gutterPositionPx - width

                    Repeater {
                        model: root.blockSpans

                        delegate: Item {
                            id: row
                            required property var modelData
                            required property int index

                            width: gutter.width
                            height: 24
                            y: root.blockTopY(index)

                            Rectangle {
                                anchors.centerIn: parent
                                width: 22
                                height: 22
                                radius: ThemeManager.radiusSmall
                                color: dragArea.pressed || dragArea.containsMouse ? ThemeManager.surfaceHover : "transparent"

                                Text {
                                    anchors.centerIn: parent
                                    text: "⋮⋮"
                                    color: ThemeManager.textMuted
                                    font.pixelSize: 10
                                }

                                MouseArea {
                                    id: dragArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.SizeAllCursor

                                    onPressed: function(mouse) {
                                        root.draggingBlockIndex = index
                                        root.dragTargetIndex = index
                                    }

                                    onPositionChanged: function(mouse) {
                                        if (!pressed) return
                                        const p = row.mapToItem(gutter, mouse.x, mouse.y)
                                        root.dragTargetIndex = root.blockIndexAtY(p.y)
                                        // Autoscroll internal TextArea while dragging
                                        const margin = 24
                                        const speed = 18
                                        if (p.y < margin) {
                                            editor.flickable.contentY = Math.max(0, editor.flickable.contentY - speed)
                                        } else if (p.y > (editorWrap.height - margin)) {
                                            editor.flickable.contentY = Math.min(editor.flickable.contentHeight - editorWrap.height,
                                                                                 editor.flickable.contentY + speed)
                                        }
                                    }

                                    onReleased: {
                                        if (root.draggingBlockIndex >= 0 && root.dragTargetIndex >= 0 &&
                                            root.draggingBlockIndex !== root.dragTargetIndex) {
                                            let blocks = []
                                            for (let i = 0; i < root.blockSpans.length; i++) {
                                                blocks.push(root.blockSpans[i].raw || "")
                                            }
                                            const moved = blocks.splice(root.draggingBlockIndex, 1)[0]
                                            blocks.splice(root.dragTargetIndex, 0, moved)
                                            editor.text = blocks.join("\n\n")
                                            scheduleAutosave()
                                        }
                                        root.draggingBlockIndex = -1
                                        root.dragTargetIndex = -1
                                    }
                                }
                            }

                            Rectangle {
                                width: 16
                                height: 16
                                radius: ThemeManager.radiusSmall
                                anchors.left: parent.right
                                anchors.leftMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                color: modelData.blockType === "todo" && modelData.checked ? ThemeManager.accent : "transparent"
                                border.width: modelData.blockType === "todo" ? 2 : 0
                                border.color: ThemeManager.border
                                visible: modelData.blockType === "todo"

                                Text {
                                    anchors.centerIn: parent
                                    text: "✓"
                                    color: "white"
                                    font.pixelSize: 10
                                    visible: modelData.checked
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.toggleTodoAt(index)
                                }
                            }

                            Text {
                                anchors.left: parent.right
                                anchors.leftMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                text: "•"
                                color: ThemeManager.textMuted
                                font.pixelSize: 14
                                visible: modelData.blockType === "bulleted"
                            }
                        }
                    }
                }
            }
        }
    }

    SlashMenu {
        id: slashMenu
        objectName: "markdownSlashMenu"
        z: 9999
        excludedCommandTypes: ["pageTemplate"]
        onCommandSelected: function(command) {
            const idx = root.currentBlockIndex()
            if (idx < 0 || idx >= root.blockSpans.length) return
            const b = root.blockSpans[idx]
            const content = root.stripBlockMarkers(b.raw)

            function replaceWith(text) {
                root.replaceRange(b.start, b.end, text + "\n")
            }

            if (command.type === "date") {
                pendingDateInsertSpan = b
                datePicker.selectedDate = new Date()
                datePicker.includeTime = false
                datePicker.open()
            } else if (command.type === "datetime") {
                pendingDateInsertSpan = b
                datePicker.selectedDate = new Date()
                datePicker.includeTime = true
                datePicker.open()
            } else if (command.type === "now") {
                replaceWith(formatLocalDateTime(new Date()))
            } else if (command.type === "heading") {
                const hashes = command.level === 1 ? "#" : command.level === 2 ? "##" : "###"
                replaceWith(hashes + " " + content)
            } else if (command.type === "bulleted") {
                // Convert current block into a bulleted list block (single item to start).
                replaceWith("- " + content)
            } else if (command.type === "numbered") {
                replaceWith("1. " + content)
            } else if (command.type === "todo") {
                replaceWith("- [ ] " + content)
            } else if (command.type === "image") {
                replaceWith("![]()")
            } else if (command.type === "columns") {
                const count = command.count || 2
                let cols = []
                for (let i = 0; i < count; i++) cols.push("")
                replaceWith("<!-- zinc-columns v1 " + JSON.stringify({ cols: cols }) + " -->")
            } else if (command.type === "table") {
                const rowCount = command.rows || 3
                const columnCount = command.columns || 3
                const rows = []
                for (let row = 0; row < rowCount; ++row) {
                    const values = []
                    for (let column = 0; column < columnCount; ++column) values.push("")
                    rows.push(values)
                }
                replaceWith("<!-- zinc-table v1 " + JSON.stringify({ rows: rows }) + " -->")
            } else if (command.type === "recurring") {
                replaceWith("<!-- zinc-recurring v1 {} -->\n|   | Item | Qty |\n| :-: | --- | --- |\n| [ ] | " + content + " |  |")
            } else if (command.type === "calendar") {
                // The block codec writes the tables, so both editors store the same Markdown.
                const calendar = Calendar.serialize(Calendar.create(command.view, Calendar.today(), "journal"))
                replaceWith(MarkdownBlocks.serializeContent([{ blockType: "calendar", content: calendar }]).replace(/\n+$/, ""))
            } else if (command.type === "quote") {
                const lines = content.split("\n")
                replaceWith(lines.map(l => "> " + l).join("\n"))
            } else if (command.type === "code") {
                replaceWith("```\n" + content + "\n```")
            } else if (command.type === "divider") {
                replaceWith("---")
            } else if (command.type === "toggle") {
                replaceWith("<details><summary>" + (content === "" ? "Toggle" : content) + "</summary></details>")
            } else if (command.type === "paragraph") {
                replaceWith(content)
            } else if (command.type === "page") {
                // Placeholder page link.
                replaceWith("[Page](zinc://page/)")
            } else if (command.type === "workspaceFile" && root.filesController) {
                // Replace the slash line once the file is copied or linked; if the text moved
                // meanwhile, append the link instead of overwriting other edits.
                const requestedPageId = root.pageId
                const span = { start: b.start, end: b.end, text: editor.text.substring(b.start, b.end) }
                root.filesController.requestFileReference(!!command.folder, !!command.link, function(reference, name) {
                    if (root.pageId !== requestedPageId || root.readOnly) return
                    const link = "[" + name.replace(/([\\\[\]])/g, "\\$1") + "](zinc://page/" + reference + ")"
                    if (editor.text.substring(span.start, span.end) === span.text) root.replaceRange(span.start, span.end, link + "\n")
                    else root.replaceRange(editor.text.length, editor.text.length, "\n" + link + "\n")
                })
            }
        }
    }

    Rectangle {
        id: bottomStatsBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: visible ? bottomStatsFlow.implicitHeight + ThemeManager.spacingSmall : 0
        visible: root.editorStatsVisible && EditorPreferences.editorStatsBarLocation === "bottom"
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        z: flickable.z + 2

        Flow {
            id: bottomStatsFlow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: ThemeManager.spacingMedium
            anchors.rightMargin: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingMedium

            Text {
                objectName: "bottomBlockCount"
                visible: EditorPreferences.showBlockCount
                text: qsTranslate("EditorStats", "%Ln block(s)", "", root.bodyBlockCount)
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Text {
                visible: EditorPreferences.showWordCount
                text: qsTranslate("EditorStats", "%Ln word(s)", "", root.bodyWordCount)
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Text {
                visible: EditorPreferences.showCharacterCount
                text: qsTranslate("EditorStats", "%Ln character(s)", "", root.bodyCharacterCount)
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Text {
                visible: EditorPreferences.showCreatedDateTime && root.pageCreatedAt !== ""
                text: qsTranslate("EditorStats", "Created %1").arg(root.formatPageTimestamp(root.pageCreatedAt))
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }

            Text {
                visible: EditorPreferences.showUpdatedDateTime && root.pageUpdatedAt !== ""
                text: qsTranslate("EditorStats", "Updated %1").arg(root.formatPageTimestamp(root.pageUpdatedAt))
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }
        }
    }

    DatePickerPopup {
        id: datePicker
        z: 10000
        onAccepted: function(date) {
            const span = pendingDateInsertSpan
            pendingDateInsertSpan = null
            if (!span) return
            root.replaceRange(span.start, span.end, (datePicker.includeTime ? formatLocalDateTime(date) : formatLocalDate(date)) + "\n")
        }
        onCanceled: pendingDateInsertSpan = null
    }

    PageIconSelectorPopup {
        id: pageIconSelector
        parent: root
        currentIcon: root.pageIcon && root.pageIcon !== "" ? root.pageIcon : "📄"
        onIconSelected: function(icon) {
            root.pageIconSelected(root.pageId, icon)
        }
    }

    function generateUuid() {
        function s4() {
            return Math.floor((1 + Math.random()) * 0x10000).toString(16).substring(1)
        }
        return s4() + s4() + '-' + s4() + '-' + s4() + '-' + s4() + '-' + s4() + s4() + s4()
    }
}
