import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import Zinc 1.0
import "ScrollMath.js" as ScrollMath
import "BlockEditorEnterLogic.js" as EnterLogic
import "TextPosition.js" as TextPosition
import "blocks/ImeGuard.js" as ImeGuard
import "blocks/ToggleContent.js" as ToggleContent
import "blocks/InputTriggers.js" as InputTriggers
import "blocks/Calendar.js" as Calendar
import "Placeholders.js" as Placeholders

FocusScope {
    id: root

    property var blockLineNumbers: []

    Timer {
        id: lineNumberTimer
        interval: 0
        onTriggered: {
            if (!EditorPreferences.showLineNumbers) { root.blockLineNumbers = []; return }
            root.blockLineNumbers = Array.from({ length: blockModel.count }, (_, i) => i + 1)
        }
    }
    Connections {
        target: blockModel
        function onDataChanged() {
            if (EditorPreferences.showLineNumbers) lineNumberTimer.restart()
            root.refreshBodyEmpty()
        }
        function onCountChanged() {
            if (EditorPreferences.showLineNumbers) lineNumberTimer.restart()
            root.refreshBodyEmpty()
        }
        function onRowsMoved() { if (EditorPreferences.showLineNumbers) lineNumberTimer.restart() }
        function onBlocksLoaded() {
            if (EditorPreferences.showLineNumbers) lineNumberTimer.restart()
            root.refreshBodyEmpty()
        }
    }

    // Set by the parent while this page's content may still be arriving from sync.
    property bool contentLoadingHint: false
    property bool bodyEmpty: true
    readonly property bool showContentLoading: contentLoadingHint && bodyEmpty && pageId !== ""

    function refreshBodyEmpty() {
        const first = blockModel.count === 1 ? blockModel.get(0) : null
        bodyEmpty = blockModel.count === 0
            || (!!first && first.blockType === "paragraph" && (first.content || "") === "")
    }
    Connections {
        target: EditorPreferences
        function onShowLineNumbersChanged() { lineNumberTimer.restart() }
    }
    Component.onCompleted: lineNumberTimer.restart()

    property string cursorTabId: ""
    property var cursorStates: ({})
    property string loadedCursorKey: ""

    Connections {
        target: root
        function onCursorMoved(blockIndex, cursorPos) {
            if (root.loadedCursorKey === JSON.stringify([root.cursorTabId, root.pageId, "block"])) {
                root.cursorStates[root.loadedCursorKey] = { index: blockIndex, pos: cursorPos }
            }
        }
    }

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    property bool debugSearchUi: Qt.application.arguments.indexOf("--debug-search-ui") !== -1
    property bool debugUi: Qt.application.arguments.indexOf("--debug-ui") !== -1
    property bool debugKanban: Qt.application.arguments.indexOf("--debug-kanban") !== -1
    property var textEditContextTarget: null
    // Extension commands (src/ui/ExtensionCommandController); see MarkdownEditor for the model.
    // The installed-extensions registry; tests inject their own.
    property var extensionRegistry: ExtensionRegistry
    property var extensionContextTarget: null
    property int extensionGeneration: 0
    readonly property alias extensionCommands: extCommands
    signal extensionSettingsRequested()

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

    Connections {
        target: blockModel
        function onBlocksLoaded() { root.extensionGeneration++ }
    }

    Connections {
        target: root
        function onPageIdChanged() { root.extensionGeneration++; extCommands.cancelAll() }
    }

    // The target of an extension command: the selection of block `blockIndex` (default: the
    // current block). Cross-block selections are not sent; only the one block's own selection.
    function captureExtensionTarget(blockIndex, textControl) {
        const index = blockIndex === undefined ? currentBlockIndex : blockIndex
        const tc = textControl || (index >= 0 ? ensureBlockTextControl(blockItemAt(index)) : null)
        const row = tc && index >= 0 && index < blockModel.count ? blockModel.get(index) : null
        const hasSel = tc && ("selectionStart" in tc)
        const start = hasSel ? Math.min(tc.selectionStart, tc.selectionEnd) : 0
        const end = hasSel ? Math.max(tc.selectionStart, tc.selectionEnd) : 0
        return {
            pageId: root.pageId,
            anchorId: row ? (row.blockId || "") : "",
            text: tc && ("text" in tc) ? (tc.text || "").substring(start, end) : "", // i18n-ignore: property name
            start: start,
            end: end,
            editable: !!row && !root.readOnly && !root.isFilePage && root.pageId !== "",
            generation: root.extensionGeneration
        }
    }

    function extensionBlockIndex(blockId) {
        for (let i = 0; i < blockModel.count; i++) {
            if (blockModel.get(i).blockId === blockId) return i
        }
        return -1
    }

    function liveExtensionTarget(captured) {
        const index = extensionBlockIndex(captured.anchorId)
        const item = index >= 0 ? blockItemAt(index) : null
        const tc = item && item.textControl ? item.textControl : null
        const row = index >= 0 ? blockModel.get(index) : null
        const text = tc && ("text" in tc) ? (tc.text || "") : (row ? (row.content || "") : "")
        return {
            pageId: root.pageId,
            anchorId: row ? row.blockId : "",
            textAtRange: text.substring(captured.start, captured.end),
            selectionStart: tc && ("selectionStart" in tc) ? Math.min(tc.selectionStart, tc.selectionEnd) : 0,
            editable: index >= 0 && !root.readOnly && !root.isFilePage && root.pageId !== "",
            generation: root.extensionGeneration
        }
    }

    // `target` was captured when the menu opened; without one the current block's selection is used.
    function runExtensionCommand(packageId, commandId, target) {
        return extCommands.run(packageId, commandId, target || root.captureExtensionTarget())
    }

    function applyExtensionReplace(target, text, command) {
        const reason = extCommands.verifyTarget(target, root.liveExtensionTarget(target))
        if (reason !== "") {
            extCommands.rejectReplace(command, reason)
            return false
        }
        // The block editor's own edit path: one undo macro, then autosave.
        const index = extensionBlockIndex(target.anchorId)
        root.replaceBlockContentRange(index, target.start, target.end, text)
        return true
    }

    // ---- Document edits (docs/application-api-ownership.md section 6) ----
    // The application API's view of this editor (src/ui/application/EditorDocumentBridge): registered
    // for the page loaded here, so API reads and edits go through this editor and never around it.
    EditorDocumentBridge {
        id: docBridge
        host: root
        kind: "block"
        blockModel: blockModel
    }
    // Handle of a block of this editor for an origin binding (empty when it has no such block).
    function documentHandleForBlock(blockId) { return docBridge.handleForBlock(blockId) }
    readonly property string documentRegistrationId: docBridge.registrationId

    // The one core for edits that do not come from typing (extension results, slash and date
    // insertions, API edits): close an open typing macro so the edit is its own undo step, run the
    // model changes in one undo macro, then the normal dirty/autosave path. It never moves focus,
    // the caret, the scroll position or the tab.
    function runDocumentEdit(label, mutate) {
        finalizeTypingMacro()
        blockModel.beginUndoMacro(label)
        try {
            mutate()
        } finally {
            blockModel.endUndoMacro()
        }
        scheduleAutosave()
    }

    // `count` rows were inserted at row `at` by something other than this editor's own focused
    // operation: row-index UI state follows the rows it pointed at.
    function remapRowStateForInsert(at, count) {
        const shift = (i) => (i >= at ? i + count : i)
        if (currentBlockIndex >= 0) currentBlockIndex = shift(currentBlockIndex)
        if (selectionAnchorBlockIndex >= 0) selectionAnchorBlockIndex = shift(selectionAnchorBlockIndex)
        if (selectionFocusBlockIndex >= 0) selectionFocusBlockIndex = shift(selectionFocusBlockIndex)
        if (searchHighlightBlockIndex >= 0) searchHighlightBlockIndex = shift(searchHighlightBlockIndex)
        if (textEditContextBlockIndex >= 0) textEditContextBlockIndex = shift(textEditContextBlockIndex)
        if (pendingSlashBlockIndex >= 0) pendingSlashBlockIndex = shift(pendingSlashBlockIndex)
        if (pendingLinkBlockIndex >= 0) pendingLinkBlockIndex = shift(pendingLinkBlockIndex)
        if (pendingDateInsertBlockIndex >= 0) pendingDateInsertBlockIndex = shift(pendingDateInsertBlockIndex)
        if (focusTimer.targetIndex >= 0) focusTimer.targetIndex = shift(focusTimer.targetIndex)
        const remapEntry = (entry) => {
            const out = Object.assign({}, entry)
            if (out.beforeIndex >= 0) out.beforeIndex = shift(out.beforeIndex)
            if (out.afterIndex >= 0) out.afterIndex = shift(out.afterIndex)
            return out
        }
        cursorUndoStack = cursorUndoStack.map(remapEntry)
        cursorRedoStack = cursorRedoStack.map(remapEntry)
    }

    function remapRowStateForDelete(at) {
        const dropOrShift = (i) => (i > at ? i - 1 : (i === at ? -1 : i))
        if (currentBlockIndex > at) currentBlockIndex = currentBlockIndex - 1
        else if (currentBlockIndex === at) currentBlockIndex = blockModel.count > 0 ? Math.min(at, blockModel.count - 1) : -1
        if (selectionAnchorBlockIndex >= 0) selectionAnchorBlockIndex = dropOrShift(selectionAnchorBlockIndex)
        if (selectionFocusBlockIndex >= 0) selectionFocusBlockIndex = dropOrShift(selectionFocusBlockIndex)
        if (searchHighlightBlockIndex >= 0) searchHighlightBlockIndex = dropOrShift(searchHighlightBlockIndex)
        if (textEditContextBlockIndex >= 0) textEditContextBlockIndex = dropOrShift(textEditContextBlockIndex)
        if (pendingSlashBlockIndex >= 0) pendingSlashBlockIndex = dropOrShift(pendingSlashBlockIndex)
        if (pendingLinkBlockIndex >= 0) pendingLinkBlockIndex = dropOrShift(pendingLinkBlockIndex)
        if (pendingDateInsertBlockIndex >= 0) pendingDateInsertBlockIndex = dropOrShift(pendingDateInsertBlockIndex)
        if (focusTimer.targetIndex >= 0) focusTimer.targetIndex = dropOrShift(focusTimer.targetIndex)
        const clamp = (i) => {
            if (i < 0) return i
            if (i > at) return i - 1
            if (i === at) return blockModel.count > 0 ? Math.min(at, blockModel.count - 1) : -1
            return i
        }
        const remapEntry = (entry) => {
            const out = Object.assign({}, entry)
            if (out.beforeIndex >= 0) out.beforeIndex = clamp(out.beforeIndex)
            if (out.afterIndex >= 0) out.afterIndex = clamp(out.afterIndex)
            return out
        }
        cursorUndoStack = cursorUndoStack.map(remapEntry)
        cursorRedoStack = cursorRedoStack.map(remapEntry)
    }

    function remapRowStateForMove(from, to) {
        if (from === to) return
        const remap = (i) => {
            if (i < 0) return i
            if (i === from) return to
            if (from < to) return (i > from && i <= to) ? i - 1 : i
            return (i >= to && i < from) ? i + 1 : i
        }
        if (currentBlockIndex >= 0) currentBlockIndex = remap(currentBlockIndex)
        if (selectionAnchorBlockIndex >= 0) selectionAnchorBlockIndex = remap(selectionAnchorBlockIndex)
        if (selectionFocusBlockIndex >= 0) selectionFocusBlockIndex = remap(selectionFocusBlockIndex)
        if (searchHighlightBlockIndex >= 0) searchHighlightBlockIndex = remap(searchHighlightBlockIndex)
        if (textEditContextBlockIndex >= 0) textEditContextBlockIndex = remap(textEditContextBlockIndex)
        if (pendingSlashBlockIndex >= 0) pendingSlashBlockIndex = remap(pendingSlashBlockIndex)
        if (pendingLinkBlockIndex >= 0) pendingLinkBlockIndex = remap(pendingLinkBlockIndex)
        if (pendingDateInsertBlockIndex >= 0) pendingDateInsertBlockIndex = remap(pendingDateInsertBlockIndex)
        if (focusTimer.targetIndex >= 0) focusTimer.targetIndex = remap(focusTimer.targetIndex)
        const remapEntry = (entry) => {
            const out = Object.assign({}, entry)
            if (out.beforeIndex >= 0) out.beforeIndex = remap(out.beforeIndex)
            if (out.afterIndex >= 0) out.afterIndex = remap(out.afterIndex)
            return out
        }
        cursorUndoStack = cursorUndoStack.map(remapEntry)
        cursorRedoStack = cursorRedoStack.map(remapEntry)
    }

    // Applies an edit planned by the application API. Returns false (nothing changed) when this editor
    // cannot take it. Kinds: "insertAfter", "updateBlock", "deleteBlock", "moveBlock", "replaceAll".
    function applyDocumentEdit(plan) {
        if (!plan || readOnly || isFilePage || pageId === "") return false
        if (plan.kind === "insertAfter") {
            const anchor = blockIndexForId(plan.afterBlockId)
            const rows = plan.blocks || []
            if (anchor < 0 || rows.length === 0) return false
            const at = anchor + 1
            runDocumentEdit("API edit", function() {
                for (let i = 0; i < rows.length; i++) blockModel.insert(at + i, rows[i])
            })
            remapRowStateForInsert(at, rows.length)
            return true
        }
        if (plan.kind === "updateBlock") {
            const idx = blockIndexForId(plan.blockId)
            if (idx < 0 || !plan.block) return false
            runDocumentEdit("API edit", function() {
                blockModel.setProperty(idx, "blockType", plan.block.blockType)
                blockModel.setProperty(idx, "content", plan.block.content)
                blockModel.setProperty(idx, "language", plan.block.language || "")
                blockModel.setProperty(idx, "headingLevel", plan.block.headingLevel || 0)
                blockModel.setProperty(idx, "depth", plan.block.depth || 0)
                blockModel.setProperty(idx, "checked", !!plan.block.checked)
                blockModel.setProperty(idx, "collapsed", !!plan.block.collapsed)
            })
            return true
        }
        if (plan.kind === "deleteBlock") {
            const idx = blockIndexForId(plan.blockId)
            if (idx < 0) return false
            runDocumentEdit("API edit", function() {
                blockModel.remove(idx, 1)
            })
            remapRowStateForDelete(idx)
            return true
        }
        if (plan.kind === "moveBlock") {
            const from = blockIndexForId(plan.blockId)
            const target = blockIndexForId(plan.targetBlockId)
            if (from < 0 || target < 0 || from === target) return false
            const to = (plan.position === "before")
                ? (from < target ? target - 1 : target)
                : (from < target ? target : target + 1)
            if (from !== to) {
                runDocumentEdit("API edit", function() {
                    blockModel.move(from, to, 1)
                })
                remapRowStateForMove(from, to)
            }
            return true
        }
        if (plan.kind === "replaceAll") {
            const rows = plan.blocks || []
            if (rows.length === 0) return false
            runDocumentEdit("API edit", function() {
                if (blockModel.count > 0) blockModel.remove(0, blockModel.count)
                for (let i = 0; i < rows.length; i++) blockModel.insert(i, rows[i])
            })
            currentBlockIndex = blockModel.count > 0 ? Math.min(Math.max(currentBlockIndex, 0), blockModel.count - 1) : -1
            selectionAnchorBlockIndex = -1
            selectionFocusBlockIndex = -1
            searchHighlightBlockIndex = -1
            textEditContextBlockIndex = -1
            pendingSlashBlockIndex = -1
            pendingLinkBlockIndex = -1
            pendingDateInsertBlockIndex = -1
            focusTimer.targetIndex = -1
            cursorUndoStack = []
            cursorRedoStack = []
            return true
        }
        if (plan.kind === "batch") {
            const ops = plan.operations || []
            if (ops.length === 0) return false
            runDocumentEdit("Apply document batch", function() {
                for (let s = 0; s < ops.length; s++) {
                    const step = ops[s]
                    if (step.kind === "insertAfter") {
                        const anchor = blockIndexForId(step.afterBlockId)
                        const rows = step.blocks || []
                        if (anchor >= 0 && rows.length > 0) {
                            const at = anchor + 1
                            for (let i = 0; i < rows.length; i++) blockModel.insert(at + i, rows[i])
                            remapRowStateForInsert(at, rows.length)
                        }
                    } else if (step.kind === "updateBlock") {
                        const idx = blockIndexForId(step.blockId)
                        if (idx >= 0 && step.block) {
                            blockModel.setProperty(idx, "blockType", step.block.blockType)
                            blockModel.setProperty(idx, "content", step.block.content)
                            blockModel.setProperty(idx, "language", step.block.language || "")
                            blockModel.setProperty(idx, "headingLevel", step.block.headingLevel || 0)
                            blockModel.setProperty(idx, "depth", step.block.depth || 0)
                            blockModel.setProperty(idx, "checked", !!step.block.checked)
                            blockModel.setProperty(idx, "collapsed", !!step.block.collapsed)
                        }
                    } else if (step.kind === "deleteBlock") {
                        const idx = blockIndexForId(step.blockId)
                        if (idx >= 0) {
                            blockModel.remove(idx, 1)
                            remapRowStateForDelete(idx)
                        }
                    } else if (step.kind === "moveBlock") {
                        const from = blockIndexForId(step.blockId)
                        const target = blockIndexForId(step.targetBlockId)
                        if (from >= 0 && target >= 0 && from !== target) {
                            const to = (step.position === "before")
                                ? (from < target ? target - 1 : target)
                                : (from < target ? target : target + 1)
                            if (from !== to) {
                                blockModel.move(from, to, 1)
                                remapRowStateForMove(from, to)
                            }
                        }
                    }
                }
            })
            return true
        }
        if (plan.kind === "replaceSelection") {
            const idx = blockIndexForId(plan.blockId)
            if (idx < 0) return false
            const row = blockModel.get(idx)
            const current = row && ("content" in row) ? (row.content || "") : ""
            const a = Math.max(0, Math.min(plan.start, plan.end))
            const b = Math.max(0, Math.max(plan.start, plan.end))
            if (b > current.length) return false
            const next = current.substring(0, a) + (plan.text || "") + current.substring(b)
            runDocumentEdit("API edit", function() {
                blockModel.setProperty(idx, "content", next)
            })
            const item = blockRepeater.itemAt(idx)
            const tc = item && item.textControl ? item.textControl : null
            if (tc && ("text" in tc) && tc.text !== next) tc.text = next
            return true
        }
        return false
    }

    // A clean editor that is behind storage (hidden, a remote change not merged yet) adopts storage.
    function syncFromStorage() {
        if (dirty || pageId === "") return
        remoteMergeCoalesceTimer.stop()
        remoteRefreshDeferTimer.stop()
        _remoteMergeScheduled = false
        pendingRemoteRefresh = false
        _pendingRemoteRefreshDueAtMs = 0
        mergeBlocksFromStorage({ preserveFocus: false })
    }
    readonly property var contextMenuTextControl: textEditContextMenu.visible ? root.textEditContextTarget : null
    property int textEditContextBlockIndex: -1

    // Keep undo/redo centralized (avoid per-TextEdit undo stacks).
    Shortcut { enabled: root.visible && root.enabled; sequences: ["Ctrl+Z", "Meta+Z"]; onActivated: root.performUndo() }
    Shortcut { enabled: root.visible && root.enabled; sequences: ["Ctrl+Shift+Z", "Meta+Shift+Z", "Ctrl+Y", "Meta+Y"]; onActivated: root.performRedo() }

    // Inline formatting shortcuts (hybrid editor).
    Shortcut { enabled: root.visible && root.enabled; sequence: ShortcutPreferences.boldShortcut; onActivated: formatBar.bold() }
    Shortcut { enabled: root.visible && root.enabled; sequence: ShortcutPreferences.italicShortcut; onActivated: formatBar.italic() }
    Shortcut { enabled: root.visible && root.enabled; sequence: ShortcutPreferences.underlineShortcut; onActivated: formatBar.underline() }
    Shortcut { enabled: root.visible && root.enabled; sequence: ShortcutPreferences.linkShortcut; onActivated: formatBar.link() }
    Shortcut { enabled: root.visible && root.enabled; sequence: ShortcutPreferences.toggleFormatBarShortcut; onActivated: formatBar.collapsed = !formatBar.collapsed }

    Shortcut { enabled: root.visible && root.enabled; context: Qt.WidgetWithChildrenShortcut; sequences: ["Ctrl+Home", "Meta+Home"]; onActivated: root.focusDocumentStart() }
    Shortcut { enabled: root.visible && root.enabled; context: Qt.WidgetWithChildrenShortcut; sequences: ["Ctrl+End", "Meta+End"]; onActivated: root.focusDocumentEnd() }

    // Cursor restore for undo/redo (best-effort, grouped typing).
    property bool typingMacroActive: false
    property int typingMacroBlockIndex: -1
    property int typingMacroStartPos: -1
    property int typingMacroEndPos: -1
    property var cursorUndoStack: []
    property var cursorRedoStack: []

    Timer {
        id: typingMacroTimer
        interval: 650
        repeat: false
        onTriggered: root.finalizeTypingMacro()
    }

    Timer {
        id: keyboardSelectionGuardTimer
        interval: 250
        repeat: false
        onTriggered: root.keyboardSelecting = false
    }

    Timer {
        id: editorStatsTimer
        interval: 250
        repeat: false
        onTriggered: root.updateEditorStats()
    }

    // UUID generator (Qt.uuidCreate requires Qt 6.4+)
    function generateUuid() {
        function s4() {
            return Math.floor((1 + Math.random()) * 0x10000).toString(16).substring(1)
        }
        return s4() + s4() + '-' + s4() + '-' + s4() + '-' + s4() + '-' + s4() + s4() + s4()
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

    function formatPageTimestamp(value) {
        const raw = (value || "").trim()
        if (raw === "") return ""
        const parsed = parseLocalDateOrDateTime(raw)
        if (!parsed) return raw
        return formatLocalDateTime(parsed.date)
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
        const markdown = blockModel.serializeContentToMarkdown()
        if (EditorPreferences.showCharacterCount) bodyCharacterCount = markdown.length
        if (EditorPreferences.showWordCount) bodyWordCount = countWords(markdown)
    }

    function defaultKanbanContent() {
        return JSON.stringify({ columns: Placeholders.kanbanBoard() })
    }

    function defaultRecurringListContent() {
        return JSON.stringify({ columns: Placeholders.recurringListColumns(), items: [] })
    }

    function defaultCalendarContent(view) {
        return Calendar.serialize(Calendar.create(view, Calendar.today(), "journal"))
    }

    function defaultTableContent(rowCount, columnCount) {
        const rows = []
        for (let row = 0; row < Math.max(1, rowCount || 3); ++row) {
            const values = []
            for (let column = 0; column < Math.max(1, columnCount || 3); ++column) {
                values.push("")
            }
            rows.push(values)
        }
        return JSON.stringify({ rows: rows })
    }

    function defaultChatContent() {
        return JSON.stringify({ prompt: "", responseBlockId: "", status: "" })
    }

    // Page context for an LLM chat; earlier replies' reasoning toggles are left out.
    function currentPageMarkdown() {
        return blockModel.serializeChatContextMarkdown()
    }

    function blockIndexForId(blockId) {
        if (!blockId || blockId === "") return -1
        for (let i = 0; i < blockModel.count; i++) {
            if (blockModel.blockId(i) === blockId) return i
        }
        return -1
    }

    function chatOutputBlockId(chatBlockIndex, existingBlockId) {
        const existingIndex = blockIndexForId(existingBlockId)
        if (existingIndex >= 0) return existingBlockId

        const responseBlock = {
            blockId: generateUuid(),
            blockType: "paragraph",
            content: "",
            depth: 0,
            checked: false,
            collapsed: false,
            language: "",
            headingLevel: 0
        }
        blockModel.insert(Math.min(blockModel.count, chatBlockIndex + 1), responseBlock)
        return responseBlock.blockId
    }

    function updateChatOutputBlock(blockId, content) {
        const idx = blockIndexForId(blockId)
        if (idx < 0) return
        blockModel.setPropertyWithoutUndo(idx, "blockType", "paragraph")
        blockModel.setPropertyWithoutUndo(idx, "content", content || "")
    }

    function finishChatOutputBlock(blockId, content) {
        updateChatOutputBlock(blockId, content)
        scheduleAutosave()
    }

    // The toggle block holding a chat reply's reasoning, inserted just above the reply.
    function chatReasoningBlockId(chatBlockIndex, responseBlockId, existingBlockId, collapsed) {
        const existingIndex = blockIndexForId(existingBlockId)
        if (existingIndex >= 0) return existingBlockId

        const responseIndex = blockIndexForId(responseBlockId)
        const reasoningBlock = {
            blockId: generateUuid(),
            blockType: "toggle",
            content: "",
            depth: 0,
            checked: false,
            collapsed: !!collapsed,
            language: "",
            headingLevel: 0
        }
        const at = responseIndex >= 0 ? responseIndex : chatBlockIndex + 1
        blockModel.insert(Math.max(0, Math.min(blockModel.count, at)), reasoningBlock)
        return reasoningBlock.blockId
    }

    function updateChatReasoningBlock(blockId, content) {
        const idx = blockIndexForId(blockId)
        if (idx < 0) return
        blockModel.setPropertyWithoutUndo(idx, "blockType", "toggle")
        blockModel.setPropertyWithoutUndo(idx, "content", content || "")
    }

    function removeChatOutputBlock(blockId) {
        const idx = blockIndexForId(blockId)
        if (idx < 0) return
        blockModel.remove(idx)
        scheduleAutosave()
    }

    function createChatInputBlockAfter(blockId) {
        const idx = blockIndexForId(blockId)
        if (idx < 0) return ""
        const next = blockModel.get(idx + 1)
        if (next && next.blockType === "chat") return next.blockId || ""

        const inputBlock = {
            blockId: generateUuid(),
            blockType: "chat",
            content: defaultChatContent(),
            depth: 0,
            checked: false,
            collapsed: false,
            language: "",
            headingLevel: 0
        }
        blockModel.insert(Math.min(blockModel.count, idx + 1), inputBlock)
        scheduleAutosave()
        return inputBlock.blockId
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
        let hasTime = false
        if (parts.length > 1) {
            const tm = (parts[1] || "").match(/^(\\d{2}):(\\d{2})/)
            if (tm) {
                h = parseInt(tm[1], 10)
                min = parseInt(tm[2], 10)
                hasTime = true
            }
        }
        return { date: new Date(y, mo, d, h, min), hasTime: hasTime }
    }

    // Opens the journal page of a date ("yyyy-MM-dd", optionally with a time), creating it on first use.
    function openDatePage(value) {
        const date = String(value || "").slice(0, 10)
        const pageId = DataStore && DataStore.ensureDailyPage ? DataStore.ensureDailyPage(date) : ""
        if (!pageId) return false
        root.navigateToPage(pageId)
        return true
    }

    function openDateEditor(blockIndex, initialValue) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        const parsed = parseLocalDateOrDateTime(initialValue)
        pendingDateInsertBlockIndex = blockIndex
        datePicker.selectedDate = parsed ? parsed.date : new Date()
        datePicker.includeTime = parsed ? parsed.hasTime : false
        datePicker.open()
    }
    
    property string pageTitle: ""
    property string pageIcon: "📄"
    property string pageCreatedAt: ""
    property string pageUpdatedAt: ""
    property string pageId: ""
    // Markdown files under Files: the title is the file name and cannot be edited here.
    readonly property bool isFilePage: !!DataStore && pageId !== "" && DataStore.isFilePageId(pageId)
    property bool readOnly: false
    property bool fullWidth: false
    // Desktop keeps the page icon in the left gutter so the title lines up with block text.
    readonly property int pageIconGutterWidth: 36 + ThemeManager.spacingSmall
    // How far Block.qml's drag/select gutter (and the line numbers beside it) reaches left of a block.
    readonly property int blockGutterReach: 38 - ThemeManager.spacingSmall
    // Full width only reserves the block gutter: none on touch, which has no drag gutter, unless numbers show.
    readonly property int fullWidthHorizontalGutter: formatBar._isMobile && !EditorPreferences.showLineNumbers
        ? 0 : blockGutterReach
    property int topLeftReservedWidth: 0
    property int topRightReservedWidth: 0
    property alias formattingBarCollapsed: formatBar.collapsed
    property alias formattingBarHidden: formatBar.mobileHidden
    readonly property int topOverlayReservedHeight: formatBarWrap.height
    property bool mobileKeyboardDismissEnabled: AndroidUtils.isAndroid() || PlatformInfo.os === "ios"
    property double lastLocalEditMs: 0
    property bool pendingRemoteRefresh: false
    property bool _remoteMergeScheduled: false
    property double _lastRemoteMergeMs: 0
    property double _pendingRemoteRefreshDueAtMs: 0
    property bool renderBlocksWhenNotFocused: true
    property int blockSelectDelayMs: AndroidUtils.isAndroid() ? 250 : 0
    property bool realtimeSyncEnabled: false
    // A peer is connected but realtime sync is unconfirmed (no presence yet, or its autosync is
    // off). Saves feed outgoing sync, so flush sooner than offline without per-keystroke writes.
    property bool peerSyncConnected: false
    readonly property int autosaveDebounceMs: realtimeSyncEnabled ? 1 : peerSyncConnected ? 250 : 1000
    readonly property int autosaveMaxFlushMs: realtimeSyncEnabled ? 50 : peerSyncConnected ? 500 : 2000
    property bool dirty: false
    property bool debugSyncUi: false
    property string lastSavedMarkdown: ""
    property double lastSavedAtMs: 0
    property int bodyWordCount: 0
    property int bodyCharacterCount: 0
    readonly property int bodyBlockCount: blockModel.count
    readonly property bool editorStatsVisible: EditorPreferences.showBlockCount
        || EditorPreferences.showWordCount
        || EditorPreferences.showCharacterCount
        || EditorPreferences.showCreatedDateTime
        || EditorPreferences.showUpdatedDateTime
    
    signal blockFocused(int index)
    signal cursorMoved(int blockIndex, int cursorPos)
    signal contentSaved(string pageId)
    signal titleEdited(string newTitle)
    signal titleEditingFinished(string pageId, string newTitle)
    signal pageIconSelected(string pageId, string icon)
    signal externalLinkRequested(string url)
    signal navigateToPage(string targetPageId)
    // Main's WorkspaceFilesPane: pickers and confirmations for the File/Folder slash commands.
    property var filesController: null
    signal showPagePicker(int blockIndex)
    signal createChildPageRequested(string title, int blockIndex)
    signal createChildPageInlineRequested(string title, int blockIndex, int replaceStart, int replaceEnd)
    signal createChildPageFromTemplateInlineRequested(string templatePageId, int blockIndex, int replaceStart, int replaceEnd)

    property bool showRemoteCursor: false
    property string remoteCursorPageId: ""
    property int remoteCursorBlockIndex: -1
    property int remoteCursorPos: -1
    property var remoteCursors: []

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
    
    property var availablePages: []  // Set by parent to provide page list for linking
    // Set by parent: returns the template pages offered by the "Page from Template" slash command.
    property var templatePagesProvider: null
    property bool selectionDragging: false
    property bool blockRangeSelecting: false
    property bool keyboardSelecting: false
    property int selectionAnchorBlockIndex: -1
    property int selectionFocusBlockIndex: -1
    property int selectionAnchorPos: -1
    property int selectionFocusPos: -1
    property point lastSelectionPoint: Qt.point(0, 0)

    property bool reorderDragging: false
    property int reorderBlockIndex: -1
    property point lastReorderPoint: Qt.point(0, 0)

    property bool debugSelection: Qt.application.arguments.indexOf("--debug-selection") !== -1
    property int pendingDateInsertBlockIndex: -1
    property string titleEditingPageId: ""
    property string titleEditingOriginalTitle: ""
    property int pendingSlashBlockIndex: -1
    property int pendingSlashReplaceStart: -1
    property int pendingSlashReplaceEnd: -1
    property bool pendingSlashInline: false
    property var pendingInlineDateInsert: null

    function slashTokenAt(text, cursorPos) {
        return InputTriggers.slashTokenAt(text, cursorPos)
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
        return { start: tokenStart, end: tokenEnd, cursorAfter: pos }
    }

    function debugTextPreview(text) {
        const s = text || ""
        const maxLen = 240
        if (s.length <= maxLen) return s
        return s.substring(0, maxLen) + "...<+" + (s.length - maxLen) + " chars>"
    }

    function debugBlockSummary(blocks) {
        const out = []
        const items = blocks || []
        for (let i = 0; i < items.length; i++) {
            const b = items[i] || {}
            const content = b.content || ""
            out.push({
                index: i,
                blockType: b.blockType || "",
                contentLength: content.length,
                contentPreview: debugTextPreview(content),
                depth: b.depth || 0,
                checked: !!b.checked,
                collapsed: !!b.collapsed,
                language: b.language || "",
                headingLevel: b.headingLevel || 0
            })
        }
        return out
    }

    function logCopyPaste(eventName, details) {
        if (!root.debugUi) return
        let payload = ""
        try {
            payload = JSON.stringify(details || {})
        } catch (e) {
            payload = "" + details
        }
        console.log("DEBUG_UI: BlockEditor copyPaste", eventName, payload)
    }

    // --debug-ui: records what the editor shows for a while after each page load, to diagnose
    // content that is loaded but not visible (e.g. scrolled out of the viewport).
    readonly property int debugLoadTraceWindowMs: 15000
    property double debugLoadTraceStartMs: 0
    property bool debugLoadTraceFrameLogged: false

    function startLoadTrace() {
        if (!root.debugUi) return
        debugLoadTraceStartMs = Date.now()
        debugLoadTraceFrameLogged = false
        logLoadTrace("loaded")
    }

    function loadTraceSnapshot() {
        const first = blockRepeater.count > 0 ? blockRepeater.itemAt(0) : null
        const firstY = first ? first.mapToItem(flickable.contentItem, 0, 0).y : -1
        return {
            pageId: root.pageId,
            visible: root.visible,
            enabled: root.enabled,
            opacity: root.opacity,
            width: Math.round(root.width),
            height: Math.round(root.height),
            blocks: blockModel.count,
            delegates: blockRepeater.count,
            contentY: Math.round(flickable.contentY),
            contentHeight: Math.round(flickable.contentHeight),
            viewportHeight: Math.round(flickable.height),
            columnWidth: Math.round(contentColumn.width),
            columnHeight: Math.round(contentColumn.height),
            firstBlockY: Math.round(firstY),
            firstBlockHeight: first ? Math.round(first.height) : -1,
            firstBlockVisible: first ? first.visible : false,
            activeFocus: root.activeFocus
        }
    }

    function logLoadTrace(eventName, details) {
        if (!root.debugUi || debugLoadTraceStartMs <= 0) return
        const elapsedMs = Date.now() - debugLoadTraceStartMs
        if (elapsedMs > debugLoadTraceWindowMs) return
        const payload = Object.assign({ elapsedMs: elapsedMs }, loadTraceSnapshot(), details || {})
        console.log("DEBUG_UI: BlockEditor loadTrace", eventName, JSON.stringify(payload))
    }

    Timer {
        id: debugLoadTraceTimer
        interval: 500
        repeat: true
        running: root.debugUi && root.debugLoadTraceStartMs > 0 && root.visible
        onTriggered: {
            if (Date.now() - root.debugLoadTraceStartMs > root.debugLoadTraceWindowMs) {
                root.debugLoadTraceStartMs = 0
                return
            }
            root.logLoadTrace("tick")
        }
    }

    Connections {
        target: root.Window.window
        enabled: root.debugUi && root.debugLoadTraceStartMs > 0 && root.visible && !root.debugLoadTraceFrameLogged
        function onFrameSwapped() {
            root.debugLoadTraceFrameLogged = true
            root.logLoadTrace("frame")
        }
    }

    onVisibleChanged: logLoadTrace("visibleChanged")

    function expandAtNowShortcut(blockIndex, text, cursorPos) {
        const range = atNowShortcutRange(text, cursorPos)
        if (range === null) return false
        const replacement = formatLocalDateTime(new Date())
        const cursorAfter = range.start + replacement.length + 1
        replaceBlockContentRange(blockIndex, range.start, range.end, replacement, cursorAfter)
        return true
    }

    function leadingTodoMarker(text, cursorPos) {
        const original = text || ""
        // Match full-width markers (［ ］, －) too; the content keeps the characters as typed.
        const s = InputTriggers.normalize(original)
        const pos = Math.max(0, Math.min(cursorPos === undefined ? s.length : cursorPos, s.length))
        const patterns = [
            /^(\s*)-\s+\[([ xX])\](\s+)([\s\S]*)$/,
            /^(\s*)\[([ xX])\](\s+)([\s\S]*)$/
        ]
        for (let i = 0; i < patterns.length; i++) {
            const m = s.match(patterns[i])
            if (!m) continue
            const markerEnd = s.length - (m[4] || "").length
            if (pos < markerEnd) continue
            return {
                content: original.substring(markerEnd),
                checked: m[2] === "x" || m[2] === "X",
                cursorAfter: Math.max(0, pos - markerEnd)
            }
        }
        return null
    }

    function convertLeadingTodoMarker(blockIndex, text, cursorPos) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return false
        const row = blockModel.get(blockIndex)
        if (!row || row.blockType !== "paragraph") return false
        const marker = leadingTodoMarker(text, cursorPos)
        if (marker === null) return false

        blockModel.setProperty(blockIndex, "blockType", "todo")
        blockModel.setProperty(blockIndex, "checked", marker.checked)
        blockModel.setProperty(blockIndex, "content", marker.content)
        scheduleAutosave()
        scheduleLater(() => root.focusBlockAt(blockIndex, marker.cursorAfter))
        return true
    }

    function replaceBlockContentRange(blockIndex, start, end, replacement, cursorAfter) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        const item = blockRepeater.itemAt(blockIndex)
        const tc = item && item.textControl ? item.textControl : null
        const row = blockModel.get(blockIndex)
        const modelText = row && ("content" in row) ? (row.content || "") : ""
        const current = tc && ("text" in tc) ? (tc.text || "") : modelText
        const a = Math.max(0, Math.min(start, end))
        const b = Math.max(0, Math.max(start, end))
        const next = current.substring(0, a) + (replacement || "") + current.substring(b)

        runDocumentEdit("Insert", function() { blockModel.setProperty(blockIndex, "content", next) })

        if (tc && ("text" in tc) && tc.text !== next) tc.text = next
        if (tc) {
            scheduleLater(() => {
                tc.forceActiveFocus()
                const c = cursorAfter === undefined ? (a + (replacement || "").length) : cursorAfter
                if ("cursorPosition" in tc) tc.cursorPosition = Math.max(0, Math.min(c, (tc.text || "").length))
            })
        }
    }

    function slashCommandTransformsBlock(command) {
        if (!command || !("type" in command)) return false
        return command.type === "paragraph" ||
               command.type === "repl" ||
               command.type === "heading" ||
               command.type === "bulleted" ||
               command.type === "numbered" ||
               command.type === "todo" ||
               command.type === "code" ||
               command.type === "quote" ||
               command.type === "divider" ||
               command.type === "toggle"
    }

    function contentWithoutSlashToken(blockIndex, start, end) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return ""
        const item = blockRepeater.itemAt(blockIndex)
        const tc = item && item.textControl ? item.textControl : null
        const row = blockModel.get(blockIndex)
        const modelText = row && ("content" in row) ? (row.content || "") : ""
        const current = tc && ("text" in tc) ? (tc.text || "") : modelText
        const a = Math.max(0, Math.min(start, end, current.length))
        const b = Math.max(0, Math.min(Math.max(start, end), current.length))
        return current.substring(0, a) + current.substring(b)
    }

    function contentWithoutLeadingListMarker(content) {
        const s = content || ""
        const m = s.match(/^(\s*)(?:[-*•]\s+|\d+[.)]\s+|-\s+\[[ xX]\]\s+)([\s\S]*)$/)
        return m ? ((m[1] || "") + (m[2] || "")) : s
    }

    function transformBlockFromSlashCommand(blockIndex, command, content) {
        if (blockIndex < 0 || blockIndex >= blockModel.count || !command) return
        const type = command.type || "paragraph"
        if (type === "repl") {
            // A REPL cell is a code block whose language is its provider's fence (the slash
            // command carries it; see SchemeReplController.providers).
            blockModel.setProperty(blockIndex, "blockType", "code")
            blockModel.setProperty(blockIndex, "language", command.fence || "")
            blockModel.setProperty(blockIndex, "content", content || "")
            return
        }
        const nextType = type === "numbered" ? "paragraph" : type
        const markerlessContent = root.contentWithoutLeadingListMarker(content || "")
        const nextContent = type === "bulleted"
            ? ("- " + markerlessContent)
            : (type === "numbered" ? ("1. " + markerlessContent) : markerlessContent)
        blockModel.setProperty(blockIndex, "blockType", nextType)
        blockModel.setProperty(blockIndex, "content", nextContent)
        if (type === "heading") {
            blockModel.setProperty(blockIndex, "headingLevel", command.level || 1)
        } else if (type === "todo") {
            blockModel.setProperty(blockIndex, "checked", false)
        } else if (type === "toggle" && (content || "") === "") {
            blockModel.setProperty(blockIndex, "content", "Toggle")
        }
    }

    // Copies or links a picked file into the workspace, then replaces the slash token with a link
    // to it. Markdown links open in Zinc; other files open in their default application.
    function requestWorkspaceFileLink(command, blockIndex, start, end) {
        if (!root.filesController) return false
        const requestedPageId = root.pageId
        return root.filesController.requestFileReference(!!command.folder, !!command.link, function(reference, name) {
            if (root.pageId !== requestedPageId || root.readOnly) return
            root.insertPageLinkAt(blockIndex, start, end, reference, name)
        })
    }

    function insertPageLinkAt(blockIndex, start, end, pageId, pageTitle) {
        const href = "zinc://page/" + (pageId || "")
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        const item = blockRepeater.itemAt(blockIndex)
        const tc = item && item.textControl ? item.textControl : null
        const row = blockModel.get(blockIndex)
        const modelText = row && ("content" in row) ? (row.content || "") : ""
        const current = tc && ("text" in tc) ? (tc.text || "") : modelText
        const next = InlineRichText.insertLink(current,
                                               item && item.inlineRuns ? (item.inlineRuns || []) : [],
                                               start,
                                               end,
                                               pageTitle || Placeholders.untitledPage,
                                               href)
        const nextText = next && ("text" in next) ? (next.text || "") : (pageTitle || Placeholders.untitledPage)
        const nextRuns = next && ("runs" in next) ? (next.runs || []) : []
        const markup = InlineRichText.serialize(nextText, nextRuns)

        blockModel.beginUndoMacro("Insert")
        blockModel.setProperty(blockIndex, "content", markup)
        blockModel.endUndoMacro()
        scheduleAutosave()

        if (tc && ("text" in tc) && tc.text !== nextText) tc.text = nextText
        if (tc) {
            scheduleLater(() => {
                tc.forceActiveFocus()
                if ("cursorPosition" in tc) {
                    tc.cursorPosition = Math.max(0,
                                                 Math.min(next.cursorPosition === undefined ? nextText.length : next.cursorPosition,
                                                          (tc.text || "").length))
                }
            })
        }
    }

    readonly property bool hasCrossBlockSelection: selectionAnchorBlockIndex >= 0 &&
                                                  selectionFocusBlockIndex >= 0 &&
                                                  selectionAnchorBlockIndex !== selectionFocusBlockIndex
    readonly property int selectionStartBlockIndex: selectionAnchorBlockIndex >= 0 && selectionFocusBlockIndex >= 0
        ? Math.min(selectionAnchorBlockIndex, selectionFocusBlockIndex) : -1
    readonly property int selectionEndBlockIndex: selectionAnchorBlockIndex >= 0 && selectionFocusBlockIndex >= 0
        ? Math.max(selectionAnchorBlockIndex, selectionFocusBlockIndex) : -1

    function blockIndexAtEditorY(editorY) {
        if (blockRepeater.count <= 0) {
            return -1
        }
        for (let i = 0; i < blockRepeater.count; i++) {
            const item = blockRepeater.itemAt(i)
            if (!item) continue
            const top = item.mapToItem(root, 0, 0).y
            const bottom = top + item.height
            if (editorY >= top && editorY <= bottom) {
                return i
            }
        }

        const first = blockRepeater.itemAt(0)
        const last = blockRepeater.itemAt(blockRepeater.count - 1)
        if (first && editorY < first.mapToItem(root, 0, 0).y) return 0
        if (last && editorY > (last.mapToItem(root, 0, 0).y + last.height)) return blockRepeater.count - 1
        return selectionFocusBlockIndex
    }

    function clearCrossBlockSelection() {
        selectionAnchorBlockIndex = -1
        selectionFocusBlockIndex = -1
        selectionAnchorPos = -1
        selectionFocusPos = -1
        for (let i = 0; i < blockRepeater.count; i++) {
            const item = blockRepeater.itemAt(i)
            if (!item || !item.textControl) continue
            item.textControl.select(0, 0)
        }
    }

    function autoscrollForEditorPoint(editorPoint) {
        const margin = 24
        const speed = 18
        const y = editorPoint.y
        const top = flickable.contentY
        const bottom = flickable.contentY + flickable.height
        if (flickable.contentHeight <= flickable.height) return
        if (y < top + margin) {
            flickable.contentY = Math.max(0, flickable.contentY - speed)
        } else if (y > bottom - margin) {
            flickable.contentY = Math.min(flickable.contentHeight - flickable.height, flickable.contentY + speed)
        }
    }

    function blockTextControlAtEditorPoint(editorPoint) {
        const idx = blockIndexAtEditorY(editorPoint.y)
        if (idx < 0) return { index: -1, pos: -1 }
        const tc = ensureBlockTextControl(blockRepeater.itemAt(idx))
        if (!tc) return { index: idx, pos: 0 }
        const local = tc.mapFromItem(root, editorPoint.x, editorPoint.y)
        const pos = tc.positionAt(local.x, local.y)
        return { index: idx, pos: pos }
    }

    function applyCrossBlockSelection() {
        if (selectionAnchorBlockIndex < 0 || selectionFocusBlockIndex < 0) return
        const startBlock = selectionAnchorBlockIndex
        const endBlock = selectionFocusBlockIndex
        const forward = endBlock >= startBlock

        const firstBlock = forward ? startBlock : endBlock
        const lastBlock = forward ? endBlock : startBlock
        const firstPos = forward ? selectionAnchorPos : selectionFocusPos
        const lastPos = forward ? selectionFocusPos : selectionAnchorPos

        for (let i = 0; i < blockRepeater.count; i++) {
            const item = blockRepeater.itemAt(i)
            // The end blocks hold partial selections that copy reads back; fully selected middle
            // blocks are copied from the model, so they need not build an editable control.
            if (item && (i === firstBlock || i === lastBlock)) ensureBlockTextControl(item)
            if (!item || !item.textControl) continue
            const textLen = (item.textControl.text || "").length
            if (i < firstBlock || i > lastBlock) {
                item.textControl.select(0, 0)
                continue
            }
            if (i === firstBlock && i === lastBlock) {
                const a = Math.max(0, Math.min(textLen, firstPos, lastPos))
                const b = Math.max(0, Math.min(textLen, Math.max(firstPos, lastPos)))
                item.textControl.select(a, b)
                continue
            }
            if (i === firstBlock) {
                const a = Math.max(0, Math.min(textLen, firstPos))
                item.textControl.select(a, textLen)
            } else if (i === lastBlock) {
                const b = Math.max(0, Math.min(textLen, lastPos))
                item.textControl.select(0, b)
            } else {
                item.textControl.select(0, textLen)
            }
        }
    }

    function startCrossBlockSelection(editorPoint) {
        selectionDragging = true
        lastSelectionPoint = editorPoint
        const hit = blockTextControlAtEditorPoint(editorPoint)
        selectionAnchorBlockIndex = hit.index
        selectionFocusBlockIndex = hit.index
        selectionAnchorPos = hit.pos
        selectionFocusPos = hit.pos
        if (debugSelection) console.log("BlockEditor: selection start", hit.index, hit.pos)
        applyCrossBlockSelection()
    }

    function updateCrossBlockSelection(editorPoint, opts) {
        if (!selectionDragging) return
        lastSelectionPoint = editorPoint
        const allowAutoscroll = !(opts && opts.autoscroll === false)
        if (allowAutoscroll) {
            autoscrollForEditorPoint(editorPoint)
        }
        const hit = blockTextControlAtEditorPoint(editorPoint)
        if (hit.index < 0) return
        selectionFocusBlockIndex = hit.index
        selectionFocusPos = hit.pos
        if (debugSelection) console.log("BlockEditor: selection update", hit.index, hit.pos)
        applyCrossBlockSelection()
    }

    function endCrossBlockSelection() {
        selectionDragging = false
        if (debugSelection) console.log("BlockEditor: selection end")
    }

    function startBlockRangeSelection(startIndex) {
        blockRangeSelecting = true
        selectionAnchorBlockIndex = startIndex
        selectionFocusBlockIndex = startIndex
        selectionAnchorPos = 0
        selectionFocusPos = 0
        applyCrossBlockSelection()
    }

    function extendBlockRangeSelectionToIndex(targetIndex) {
        if (targetIndex < 0 || targetIndex >= blockRepeater.count) return
        const anchor = selectionAnchorBlockIndex >= 0 ? selectionAnchorBlockIndex : targetIndex
        selectionAnchorBlockIndex = anchor
        selectionFocusBlockIndex = targetIndex
        selectionAnchorPos = 0
        selectionFocusPos = 1e9
        applyCrossBlockSelection()
    }

    function updateBlockRangeSelectionByEditorY(editorY, opts) {
        if (!blockRangeSelecting) return
        lastSelectionPoint = Qt.point(0, editorY)
        const idx = blockIndexAtEditorY(editorY)
        if (idx < 0) return
        selectionFocusBlockIndex = idx
        selectionAnchorPos = 0
        selectionFocusPos = 1e9
        applyCrossBlockSelection()
        const allowAutoscroll = !(opts && opts.autoscroll === false)
        if (allowAutoscroll) {
            autoscrollForEditorPoint(Qt.point(0, editorY))
        }
    }

    function endBlockRangeSelection() {
        blockRangeSelecting = false
    }

    function selectedBlocksForMarkdown() {
        if (selectionAnchorBlockIndex < 0 || selectionFocusBlockIndex < 0) return []

        const firstBlock = selectionStartBlockIndex
        const lastBlock = selectionEndBlockIndex

        let blocks = []
        for (let i = firstBlock; i <= lastBlock; i++) {
            const model = blockModel.get(i)
            const item = blockRepeater.itemAt(i)
            let text = model.content || ""
            if (item && item.textControl) {
                const a = Math.min(item.textControl.selectionStart, item.textControl.selectionEnd)
                const b = Math.max(item.textControl.selectionStart, item.textControl.selectionEnd)
                const renderedLength = (item.textControl.text || "").length
                if (a !== b && !(a <= 0 && b >= renderedLength)) {
                    text = text.substring(a, b)
                }
            }
            blocks.push({
                blockType: model.blockType,
                content: text,
                depth: model.depth,
                checked: model.checked,
                collapsed: model.collapsed,
                language: model.language,
                headingLevel: model.headingLevel
            })
        }
        return blocks
    }

    function copyCrossBlockSelectionToClipboard() {
        if (selectionAnchorBlockIndex < 0 || selectionFocusBlockIndex < 0) {
            logCopyPaste("copy:skipNoSelection", {
                selectionAnchorBlockIndex: selectionAnchorBlockIndex,
                selectionFocusBlockIndex: selectionFocusBlockIndex
            })
            return
        }

        const blocks = selectedBlocksForMarkdown()
        const markdown = MarkdownBlocks.serializeContent(blocks)
        logCopyPaste("copy:selection", {
            pageId: pageId || "",
            blockCount: blocks.length,
            modelCount: blockModel.count,
            selectionAnchorBlockIndex: selectionAnchorBlockIndex,
            selectionFocusBlockIndex: selectionFocusBlockIndex,
            selectionStartBlockIndex: selectionStartBlockIndex,
            selectionEndBlockIndex: selectionEndBlockIndex,
            selectionAnchorPos: selectionAnchorPos,
            selectionFocusPos: selectionFocusPos,
            blocks: debugBlockSummary(blocks)
        })
        logCopyPaste("copy:payload", {
            length: markdown.length,
            lineCount: markdown.length === 0 ? 0 : markdown.split("\n").length,
            markdown: markdown
        })
        Clipboard.setBlocksMarkdown(markdown)
        logCopyPaste("copy:clipboardWritten", {
            length: markdown.length
        })
    }

    function deleteCrossBlockSelection() {
        if (!hasCrossBlockSelection) return false

        finalizeTypingMacro()
        const firstBlock = selectionStartBlockIndex
        const lastBlock = selectionEndBlockIndex
        if (firstBlock < 0 || lastBlock < firstBlock) return false

        const before = currentFocusSnapshot()
        blockModel.beginUndoMacro("Delete")
        let ended = false
        try {
            for (let i = lastBlock; i >= firstBlock; i--) {
                blockModel.remove(i)
            }
            if (blockModel.count === 0) {
                blockModel.append({
                    blockId: generateUuid(),
                    blockType: "paragraph",
                    content: "",
                    depth: 0,
                    checked: false,
                    collapsed: false,
                    language: "",
                    headingLevel: 0
                })
            }
            blockModel.endUndoMacro()
            ended = true
        } finally {
            if (!ended) blockModel.endUndoMacro()
        }

        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1
        const nextIndex = Math.max(0, Math.min(firstBlock, blockModel.count - 1))
        cursorUndoStack.push({
            kind: "Delete",
            undoIndexAfter: undoIndex,
            beforeIndex: before.index,
            beforePos: before.pos,
            afterIndex: nextIndex,
            afterPos: 0
        })
        cursorRedoStack = []

        scheduleAutosave()
        clearCrossBlockSelection()
        focusTimer.targetIndex = nextIndex
        focusTimer.targetCursorPos = 0
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
        return true
    }

    function selectAllBlocks() {
        const count = blockRepeater.count
        if (count <= 0) return false
        finalizeTypingMacro()
        keyboardSelecting = true
        keyboardSelectionGuardTimer.restart()
        selectionAnchorBlockIndex = 0
        selectionAnchorPos = 0
        selectionFocusBlockIndex = count - 1
        selectionFocusPos = 1e9
        applyCrossBlockSelection()
        return true
    }

    // Ctrl+A selects the focused block's text first; once that text is fully
    // selected (or the block has none, like an image) it selects every block.
    function shouldSelectAllBlocksOnCtrlA() {
        if (hasCrossBlockSelection) return true
        const tc = activeCursorTargetState().target
        if (!tc || tc === titleInput || !("text" in tc) || !("selectionStart" in tc) || !("selectionEnd" in tc)) return false
        const textLen = (tc.text || "").length
        const a = Math.min(tc.selectionStart, tc.selectionEnd)
        const b = Math.max(tc.selectionStart, tc.selectionEnd)
        return textLen === 0 || (a <= 0 && b >= textLen)
    }

    function cutCrossBlockSelectionToClipboard() {
        if (!hasCrossBlockSelection) return false
        copyCrossBlockSelectionToClipboard()
        return deleteCrossBlockSelection()
    }

    function moveCurrentBlockByShortcut(direction) {
        const from = currentBlockIndex
        const to = from + direction
        if (from < 0 || to < 0 || from >= blockModel.count || to >= blockModel.count) return false

        blockModel.move(from, to, 1)
        currentBlockIndex = to
        scheduleAutosave()
        focusTimer.targetIndex = to
        focusTimer.targetCursorPos = -1
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
        return true
    }

    function openCrossBlockContextMenuAt(editorX, editorY) {
        if (!hasCrossBlockSelection) return
        multiBlockContextMenu.popup(editorX, editorY)
    }

    function textControlHasSelection(control) {
        return control &&
            ("selectionStart" in control) &&
            ("selectionEnd" in control) &&
            control.selectionStart !== control.selectionEnd
    }

    function openTextContextMenuForBlock(blockIndex, textControl, localX, localY) {
        const tc = textControl || ensureBlockTextControl(blockItemAt(blockIndex))
        if (!tc) return false

        currentBlockIndex = blockIndex
        textEditContextTarget = tc
        textEditContextBlockIndex = blockIndex
        tc.forceActiveFocus()

        if (localX !== undefined && localY !== undefined && "positionAt" in tc && "cursorPosition" in tc) {
            const pos = tc.positionAt(localX, localY)
            const hasSelection = textControlHasSelection(tc)
            const start = hasSelection ? Math.min(tc.selectionStart, tc.selectionEnd) : -1
            const end = hasSelection ? Math.max(tc.selectionStart, tc.selectionEnd) : -1
            if (!hasSelection || pos < start || pos > end) {
                tc.cursorPosition = Math.max(0, pos)
            }
        }

        spellingMenu.prepare(tc, localX !== undefined && localY !== undefined
                             ? tc.positionAt(localX, localY) : tc.cursorPosition)
        extensionContextTarget = captureExtensionTarget(blockIndex, tc)

        if (localX !== undefined && localY !== undefined && "mapToItem" in tc) {
            const p = tc.mapToItem(root, localX, localY)
            textEditContextMenu.popup(p.x, p.y)
        } else if ("cursorRectangle" in tc && "mapToItem" in tc) {
            const caret = tc.cursorRectangle
            const p = tc.mapToItem(root, caret.x, caret.y + caret.height)
            textEditContextMenu.popup(p.x, p.y)
        } else {
            textEditContextMenu.popup()
        }
        return true
    }

    function openTextContextMenuForFocusedBlock() {
        const state = activeTextBlockCursorState()
        const tc = state.target
        if (!tc) return false

        return openTextContextMenuForBlock(state.index, tc)
    }

    function pasteFromClipboard(atIndex) {
        if (pasteBlocksFromClipboard(atIndex)) {
            return true
        }
        if (pasteTableFromClipboard(atIndex)) {
            return true
        }
        if (Clipboard.hasImage && Clipboard.hasImage()) {
            return pasteImageFromClipboard(atIndex)
        }
        return false
    }

    // The context menu must take the same path as Ctrl+V so images and block payloads
    // are handled; TextEdit.paste() alone only inserts text.
    function pasteIntoTextContextTarget() {
        const tc = root.textEditContextTarget
        logCopyPaste("paste:contextMenu", {
            hasTarget: !!tc,
            blockIndex: root.textEditContextBlockIndex,
            targetFocused: !!tc && tc.activeFocus,
            clipboardTextLength: Clipboard.text().length,
            clipboardHasImage: !!(Clipboard.hasImage && Clipboard.hasImage())
        })
        if (!tc) return false
        if (pasteFromClipboard(root.textEditContextBlockIndex)) return true
        if ("paste" in tc) {
            tc.paste()
            return true
        }
        return false
    }

    // Raw markdown for these block types is never useful inside a text block.
    function parsedBlocksNeedBlockPaste(parsed) {
        return parsed.some(block => block.blockType === "code" || block.blockType === "image" || block.blockType === "table")
    }

    function pasteBlocksFromClipboard(atIndex) {
        const zincBlocks = Clipboard.blocksMarkdown()
        const markdown = zincBlocks.length > 0 ? zincBlocks : Clipboard.text()
        logCopyPaste("paste:clipboardRead", {
            atIndex: atIndex,
            currentBlockIndex: currentBlockIndex,
            fromZincBlocksMime: zincBlocks.length > 0,
            length: markdown.length,
            lineCount: markdown.length === 0 ? 0 : markdown.split("\n").length,
            isZincBlocksPayload: MarkdownBlocks.isZincBlocksPayload(markdown),
            preview: debugTextPreview(markdown),
            markdown: markdown
        })
        const parsed = MarkdownBlocks.parse(markdown)
        if (zincBlocks.length === 0 &&
            !MarkdownBlocks.isZincBlocksPayload(markdown) &&
            !parsedBlocksNeedBlockPaste(parsed)) {
            logCopyPaste("paste:skipNotZincPayload", {
                length: markdown.length,
                preview: debugTextPreview(markdown)
            })
            return false
        }
        if (!parsed || parsed.length === 0) {
            logCopyPaste("paste:skipEmptyParsed", {
                length: markdown.length
            })
            return false
        }
        logCopyPaste("paste:parsed", {
            parsedCount: parsed.length,
            blocks: debugBlockSummary(parsed)
        })

        root.finalizeTypingMacro()
        const before = currentFocusSnapshot()
        blockModel.beginUndoMacro("Paste")
        let ended = false
        try {
        const blocks = []
        for (let i = 0; i < parsed.length; i++) {
            const b = parsed[i]
            blocks.push({
                blockId: generateUuid(),
                blockType: b.blockType || "paragraph",
                content: b.content || "",
                depth: b.depth || 0,
                checked: b.checked || false,
                collapsed: b.collapsed || false,
                language: b.language || "",
                headingLevel: b.headingLevel || 0
            })
        }

        const target = (atIndex >= 0 && atIndex < blockModel.count) ? atIndex : currentBlockIndex
        let insertAt = Math.max(0, target + 1)
        let lastInsertedIndex = -1
        logCopyPaste("paste:insertPlan", {
            requestedAtIndex: atIndex,
            target: target,
            initialInsertAt: insertAt,
            beforeFocusIndex: before.index,
            beforeFocusPos: before.pos,
            modelCountBefore: blockModel.count,
            blocks: debugBlockSummary(blocks)
        })
        if (target >= 0 && target < blockModel.count) {
            const current = blockModel.get(target)
            if (current.blockType === "paragraph" && (current.content || "") === "") {
                logCopyPaste("paste:replaceEmptyParagraph", {
                    target: target,
                    currentBlockType: current.blockType,
                    currentContentLength: (current.content || "").length
                })
                blockModel.remove(target)
                blockModel.insert(target, blocks[0])
                insertAt = target + 1
                lastInsertedIndex = target
                blocks.shift()
            }
        }

        for (let i = 0; i < blocks.length; i++) {
            blockModel.insert(insertAt + i, blocks[i])
            lastInsertedIndex = insertAt + i
        }
        blockModel.endUndoMacro()
        ended = true
        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1
        cursorUndoStack.push({
            kind: "Paste",
            undoIndexAfter: undoIndex,
            beforeIndex: before.index,
            beforePos: before.pos,
            afterIndex: lastInsertedIndex,
            afterPos: -1
        })
        cursorRedoStack = []
        scheduleAutosave()
        clearCrossBlockSelection()
        focusTimer.targetIndex = lastInsertedIndex >= 0 ? lastInsertedIndex : Math.max(0, target)
        focusTimer.targetCursorPos = -1
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
        logCopyPaste("paste:complete", {
            modelCountAfter: blockModel.count,
            lastInsertedIndex: lastInsertedIndex,
            focusTargetIndex: focusTimer.targetIndex,
            undoIndex: undoIndex
        })
        return true
        } finally {
            if (!ended) {
                logCopyPaste("paste:abort", {
                    modelCount: blockModel.count
                })
                blockModel.endUndoMacro()
            }
        }
    }

    function pasteTableFromClipboard(atIndex) {
        if (!Clipboard.tableJson) return false
        const tableContent = Clipboard.tableJson()
        if (!tableContent || tableContent.length === 0) return false

        const target = (atIndex >= 0 && atIndex < blockModel.count) ? atIndex : currentBlockIndex
        if (target >= 0 && target < blockModel.count) {
            const existing = blockModel.get(target)
            if (existing.blockType === "code" || existing.blockType === "table") {
                return false
            }
        }

        root.finalizeTypingMacro()
        const before = currentFocusSnapshot()
        blockModel.beginUndoMacro("Paste table")
        let ended = false
        try {
        const tableBlock = {
            blockId: generateUuid(),
            blockType: "table",
            content: tableContent,
            depth: 0,
            checked: false,
            collapsed: false,
            language: "",
            headingLevel: 0
        }

        let insertAt = Math.max(0, target + 1)
        let insertedIndex = -1
        if (target >= 0 && target < blockModel.count) {
            const current = blockModel.get(target)
            if (current.blockType === "paragraph" && (current.content || "") === "") {
                blockModel.remove(target)
                blockModel.insert(target, tableBlock)
                insertedIndex = target
            } else {
                blockModel.insert(insertAt, tableBlock)
                insertedIndex = insertAt
            }
        } else {
            blockModel.append(tableBlock)
            insertedIndex = blockModel.count - 1
        }

        blockModel.endUndoMacro()
        ended = true
        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1
        cursorUndoStack.push({
            kind: "Paste table",
            undoIndexAfter: undoIndex,
            beforeIndex: before.index,
            beforePos: before.pos,
            afterIndex: insertedIndex,
            afterPos: 0
        })
        cursorRedoStack = []
        scheduleAutosave()
        clearCrossBlockSelection()
        focusTimer.targetIndex = insertedIndex >= 0 ? insertedIndex : Math.max(0, target)
        focusTimer.targetCursorPos = 0
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
        return true
        } finally {
            if (!ended) blockModel.endUndoMacro()
        }
    }

    function pasteImageFromClipboard(atIndex) {
        if (!Clipboard.saveClipboardImage) return false
        const dataUrl = Clipboard.saveClipboardImage()
        if (!dataUrl || dataUrl.length === 0) return false
        if (!DataStore || !DataStore.saveAttachmentFromDataUrl) return false
        const attachmentId = DataStore.saveAttachmentFromDataUrl(dataUrl)
        if (!attachmentId || attachmentId.length === 0) return false
        const imageContent = JSON.stringify({ src: "image://attachments/" + attachmentId, w: 0, h: 0 })

        root.finalizeTypingMacro()
        const before = currentFocusSnapshot()
        blockModel.beginUndoMacro("Paste image")
        let ended = false
        try {
        const imageBlock = {
            blockId: generateUuid(),
            blockType: "image",
            content: imageContent,
            depth: 0,
            checked: false,
            collapsed: false,
            language: "",
            headingLevel: 0
        }

        const target = (atIndex >= 0 && atIndex < blockModel.count) ? atIndex : currentBlockIndex
        let insertAt = Math.max(0, target + 1)
        let insertedIndex = -1
        if (target >= 0 && target < blockModel.count) {
            const current = blockModel.get(target)
            if (current.blockType === "paragraph" && (current.content || "") === "") {
                blockModel.remove(target)
                blockModel.insert(target, imageBlock)
                insertAt = target + 1
                insertedIndex = target
            } else {
                blockModel.insert(insertAt, imageBlock)
                insertedIndex = insertAt
            }
        } else {
            blockModel.append(imageBlock)
            insertedIndex = blockModel.count - 1
        }

        blockModel.endUndoMacro()
        ended = true
        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1
        cursorUndoStack.push({
            kind: "Paste image",
            undoIndexAfter: undoIndex,
            beforeIndex: before.index,
            beforePos: before.pos,
            afterIndex: insertedIndex,
            afterPos: -1
        })
        cursorRedoStack = []
        scheduleAutosave()
        clearCrossBlockSelection()
        focusTimer.targetIndex = insertedIndex >= 0 ? insertedIndex : Math.max(0, target)
        focusTimer.targetCursorPos = -1
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
        return true
        } finally {
            if (!ended) blockModel.endUndoMacro()
        }
    }

    function startReorderBlock(index) {
        reorderDragging = true
        reorderBlockIndex = index
        if (debugSelection) console.log("BlockEditor: reorder start", index)
    }

    function updateReorderBlockByEditorY(editorY) {
        if (!reorderDragging) return
        lastReorderPoint = Qt.point(0, editorY)
        autoscrollForEditorPoint(Qt.point(0, editorY))
        const to = blockIndexAtEditorY(editorY)
        if (to < 0 || to === reorderBlockIndex) return
        blockModel.move(reorderBlockIndex, to, 1)
        reorderBlockIndex = to
        scheduleAutosave()
    }

    function endReorderBlock() {
        reorderDragging = false
        reorderBlockIndex = -1
        if (debugSelection) console.log("BlockEditor: reorder end")
    }

    property int pendingImageUploadBlockIndex: -1

    function startImageUpload(atIndex) {
        pendingImageUploadBlockIndex = atIndex
        openImageFileDialog()
    }

    function deleteBlockAt(blockIndex, focusAfter) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        const shouldFocus = (focusAfter === undefined) ? true : !!focusAfter
        blockModel.remove(blockIndex)
        if (blockModel.count === 0) {
            blockModel.append({
                blockId: generateUuid(),
                blockType: "paragraph",
                content: "",
                depth: 0,
                checked: false,
                collapsed: false,
                language: "",
                headingLevel: 0
            })
        }
        scheduleAutosave()
        if (shouldFocus) {
            const next = Math.max(0, Math.min(blockIndex - 1, blockModel.count - 1))
            focusTimer.targetIndex = next
            focusTimer.targetCursorPos = -1
            focusTimer.attemptsRemaining = 10
            focusTimer.start()
        }
    }

    function handleEnterPressedAt(blockIndex) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return

        const item = blockRepeater.itemAt(blockIndex)
        const tc = item && item.textControl ? item.textControl : null
        const cursorPos = (tc && ("cursorPosition" in tc)) ? tc.cursorPosition : -1

        const row = blockModel.get(blockIndex)
        if (!row) return

        const content = row.content || ""
        const rowType = row.blockType || "paragraph"
        const action = EnterLogic.enterAction({
            blockIndex: blockIndex,
            cursorPos: cursorPos,
            blockType: rowType,
            content: content,
        })

        if (!action || !("kind" in action) || action.kind === "noop") return

        if (action.kind === "convertTodoToParagraph") {
            // Changing blockType swaps the delegate and destroys the focused
            // TextEdit, so convert after the key event and refocus the paragraph.
            scheduleLater(() => root.convertTodoToParagraphAt(blockIndex, 0))
            return
        }

        if (action.kind === "convertBulletedToParagraph") {
            blockModel.setProperty(blockIndex, "blockType", "paragraph")
            blockModel.setProperty(blockIndex, "content", "")
            return
        }

        if (action.kind === "convertNumberedToParagraph") {
            blockModel.setProperty(blockIndex, "blockType", "paragraph")
            blockModel.setProperty(blockIndex, "content", "")
            return
        }

        if (action.kind !== "insert") return

        const insertIndex = action.insertIndex
        const newBlockType = action.newBlockType || "paragraph"
        const initialContent = action.initialContent || ""
        const focusCursorPos = ("focusCursorPos" in action) ? action.focusCursorPos : 0
        const newChecked = false
        const newBlock = {
            blockId: generateUuid(),
            blockType: newBlockType,
            content: initialContent,
            depth: row.depth || 0,
            checked: newChecked,
            collapsed: false,
            language: "",
            headingLevel: 0
        }

        // Defer model mutation until after the key event finishes dispatching.
        // Inserting above the currently-focused delegate can otherwise cause
        // teardown/rebind while the TextEdit is still processing Enter.
        const capturedInsertIndex = insertIndex
        const capturedNewBlock = newBlock
        scheduleLater(() => {
            blockModel.insert(capturedInsertIndex, capturedNewBlock)
            scheduleAutosave()

            // Focus the new block after a brief delay
            focusTimer.targetIndex = capturedInsertIndex
            focusTimer.targetCursorPos = focusCursorPos
            focusTimer.attemptsRemaining = 10
            focusTimer.start()
        })
    }

    function insertParagraphAboveBlock(blockIndex) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        const row = blockModel.get(blockIndex)
        const newBlock = {
            blockId: generateUuid(),
            blockType: "paragraph",
            content: "",
            depth: row ? (row.depth || 0) : 0,
            checked: false,
            collapsed: false,
            language: "",
            headingLevel: 0
        }

        const insertIndex = blockIndex
        scheduleLater(() => {
            blockModel.insert(insertIndex, newBlock)
            scheduleAutosave()
            focusTimer.targetIndex = insertIndex
            focusTimer.targetCursorPos = 0
            focusTimer.attemptsRemaining = 10
            focusTimer.start()
        })
    }
    
    function loadPage(id) {
        if (root.debugSearchUi) {
            console.log("SEARCHUI: BlockEditor.loadPage id=", id, "current=", pageId)
        }
        // Save current page first if we have one
        if (pageId && pageId !== "" && pageId !== id && !flushIfDirty()) return false
        loadedCursorKey = ""
        focusTimer.stop()
        clearCrossBlockSelection()

        // Register with the application API before storage is read (new registration: older block handles expire).
        docBridge.beginLoad(id)
        pageId = id
        blockModel.clearUndoStack()
        blockModel.clear()
        
        // Try to load markdown from storage
        if (!loadMarkdownFromStorage(id)) {
            // Add initial empty paragraph if nothing saved
            blockModel.append({
                blockId: generateUuid(),
                blockType: "paragraph",
                content: "",
                depth: 0,
                checked: false,
                collapsed: false,
                language: "",
                headingLevel: 0
            })
        }
        docBridge.endLoad()
        loadedCursorKey = JSON.stringify([cursorTabId, id, "block"])
        if (visible && enabled && cursorStates[loadedCursorKey]) scheduleLater(() => root.focusContent())
        scheduleEditorStatsUpdate()
        startLoadTrace()
    }

    function clearPage() {
        docBridge.unregister()
        saveTimer.stop()
        remoteMergeCoalesceTimer.stop()
        remoteRefreshDeferTimer.stop()
        _remoteMergeScheduled = false
        loadedCursorKey = ""
        focusTimer.stop()
        clearCrossBlockSelection()
        pendingRemoteRefresh = false
        dirty = false
        pageId = ""
        blockModel.clearUndoStack()
        blockModel.clear()
        bodyWordCount = 0
        bodyCharacterCount = 0
    }
    
    function saveBlocks() {
        if (readOnly || !pageId || pageId === "") return false
        
        try {
            const markdown = blockModel.serializeContentToMarkdown()
            // savePageContentMarkdown emits pageContentChanged synchronously; record the save
            // first so that echo is recognized instead of merged back over the live blocks.
            const previousMarkdown = lastSavedMarkdown
            const previousSavedAtMs = lastSavedAtMs
            lastSavedMarkdown = markdown
            lastSavedAtMs = Date.now()
            if (!DataStore || !DataStore.savePageContentMarkdown(pageId, markdown)) {
                lastSavedMarkdown = previousMarkdown
                lastSavedAtMs = previousSavedAtMs
                return false
            }
            if (EditorPreferences.showCharacterCount) bodyCharacterCount = markdown.length
            if (EditorPreferences.showWordCount) bodyWordCount = countWords(markdown)
            if (DataStore) {
                if (debugSyncUi) {
                    console.log("SYNCUI: BlockEditor contentSaved pageId=", pageId, "ts=", Date.now())
                }
                root.contentSaved(pageId)
            }
            return true
        } catch (e) {
            console.log("Error saving blocks:", e)
            return false
        }
    }
    
    function loadFromMarkdown(markdown) {
        blockModel.clear()
        const loaded = blockModel.loadFromMarkdown(markdown || "")
        scheduleEditorStatsUpdate()
        return loaded
    }

    function loadMarkdownFromStorage(id) {
        try {
            const markdown = DataStore ? DataStore.getPageContentMarkdown(id) : ""
            lastSavedMarkdown = markdown || ""
            if (markdown && markdown !== "") {
                return loadFromMarkdown(markdown)
            }
        } catch (e) {
            console.log("Error loading blocks:", e)
        }
        return false
    }
    
    // Auto-save timer
    Timer {
        id: saveTimer
        interval: root.autosaveDebounceMs
        onTriggered: root.flushIfDirty()
    }

    // Ensure we still flush periodically even during continuous typing (debounce-only can starve).
    Timer {
        id: maxFlushTimer
        interval: root.autosaveMaxFlushMs
        repeat: true
        running: root.dirty
        onTriggered: root.flushIfDirty()
    }

    // Coalesce rapid remote updates: merge at most once per burst to avoid rebuilding
    // ImageBlocks and re-requesting images on every keystroke from the other device.
    // First update in a burst merges immediately; subsequent ones coalesce.
    Timer {
        id: remoteMergeCoalesceTimer
        interval: root.realtimeSyncEnabled ? 25 : 100
        onTriggered: {
            root._remoteMergeScheduled = false
            root._lastRemoteMergeMs = Date.now()
            root.mergeBlocksFromStorage()
        }
    }

    Timer {
        id: remoteRefreshDeferTimer
        interval: 1
        repeat: false
        onTriggered: root.flushPendingRemoteRefreshIfReady()
    }

    function flushIfDirty() {
        if (!dirty) return true
        if (debugSyncUi) {
            console.log("SYNCUI: BlockEditor flushIfDirty pageId=", pageId, "realtime=", realtimeSyncEnabled, "ts=", Date.now())
        }
        saveTimer.stop()
        if (!saveBlocks()) return false
        dirty = false
        return true
    }
    
    function scheduleAutosave() {
        if (readOnly) return
        lastLocalEditMs = Date.now()
        dirty = true
        if (debugSyncUi) {
            console.log("SYNCUI: BlockEditor scheduleAutosave pageId=", pageId, "realtime=", realtimeSyncEnabled, "ts=", lastLocalEditMs)
        }
        saveTimer.restart()
        scheduleEditorStatsUpdate()
    }

    function mergeBlocksFromStorage(options) {
        if (!pageId || pageId === "") return
        const mergeT0 = debugSyncUi ? Date.now() : 0
        try {
            const readT0 = debugSyncUi ? Date.now() : 0
            const markdown = DataStore ? DataStore.getPageContentMarkdown(pageId) : ""
            if (!markdown) return
            const afterRead = debugSyncUi ? Date.now() : 0
            lastSavedMarkdown = markdown
            const preserveFocus = !(options && options.preserveFocus === false)
            const mobileImeVisible = (PlatformInfo.os !== "android") || Qt.inputMethod.visible
            const restoreFocus = preserveFocus && currentBlockIndex >= 0 && mobileImeVisible
            const restoreIndex = currentBlockIndex
            let restorePos = -1
            if (restoreFocus) {
                const item = blockRepeater.itemAt(restoreIndex)
                if (item && item.textControl && item.textControl.activeFocus && ("cursorPosition" in item.textControl)) {
                    restorePos = item.textControl.cursorPosition
                } else {
                    // Only refocus when a text control was already focused; otherwise avoid opening the IME.
                    restorePos = -1
                }
            }
            const fastT0 = debugSyncUi ? Date.now() : 0
            if (blockModel.replaceMarkdownContentIfBlockShapeUnchanged(markdown)) {
                if (debugSyncUi && mergeT0 > 0) {
                    console.log("SYNC_PROFILE: BlockEditor mergeBlocksFromStorage fastContentOnly_ms=", Date.now() - fastT0,
                                "total_ms=", Date.now() - mergeT0,
                                "read_ms=", afterRead - readT0,
                                "markdownLen=", markdown.length,
                                "blocks=", blockModel.count)
                }
                return
            }
            if (blockModel.replaceSingleParagraphMarkdownIfPossible(markdown)) {
                if (debugSyncUi && mergeT0 > 0) {
                    console.log("SYNC_PROFILE: BlockEditor mergeBlocksFromStorage fastSingleParagraph_ms=", Date.now() - mergeT0,
                                "read_ms=", afterRead - readT0,
                                "markdownLen=", markdown.length)
                }
                return
            }
            const loadT0 = debugSyncUi ? Date.now() : 0
            loadFromMarkdown(markdown)
            const afterLoad = debugSyncUi ? Date.now() : 0
            if (restoreFocus && restorePos >= 0) {
                const idx = Math.max(0, Math.min(restoreIndex, blockModel.count - 1))
                const pos = restorePos
                scheduleLater(() => root.focusBlockAt(idx, pos))
            }
            if (debugSyncUi && mergeT0 > 0) {
                console.log("SYNC_PROFILE: BlockEditor mergeBlocksFromStorage merge_ms=", Date.now() - mergeT0,
                            "read_ms=", afterRead - readT0,
                            "load_ms=", afterLoad - loadT0,
                            "markdownLen=", markdown.length)
            }
        } catch (e) {
            console.log("Error merging markdown:", e)
        }
    }

    function schedulePendingRemoteRefresh(delayMs) {
        const waitMs = Math.max(1, Math.ceil(delayMs))
        _pendingRemoteRefreshDueAtMs = Date.now() + waitMs
        remoteRefreshDeferTimer.interval = waitMs
        remoteRefreshDeferTimer.restart()
    }

    function flushPendingRemoteRefreshIfReady() {
        if (!pendingRemoteRefresh) return

        const now = Date.now()
        const graceMs = root.realtimeSyncEnabled ? 350 : 1500
        const remainingEditGraceMs = lastLocalEditMs > 0
            ? Math.max(0, graceMs - (now - lastLocalEditMs))
            : 0
        if (dirty || remainingEditGraceMs > 0) {
            schedulePendingRemoteRefresh(dirty ? Math.max(25, remainingEditGraceMs) : remainingEditGraceMs)
            return
        }

        pendingRemoteRefresh = false
        _pendingRemoteRefreshDueAtMs = 0
        mergeBlocksFromStorage()
    }

    onPageIdChanged: {
        // REPL sessions belong to the page instance (tab + page) they ran on.
        schemeRepl.releaseAll()
        replLayouts = ({})
        _replCellOrder = []
        _adoptReplOwner()
        _replCellPageId = pageId
        if (remoteMergeCoalesceTimer.running) {
            remoteMergeCoalesceTimer.stop()
            _remoteMergeScheduled = false
        }
        if (remoteRefreshDeferTimer.running) {
            remoteRefreshDeferTimer.stop()
        }
        pendingRemoteRefresh = false
        _pendingRemoteRefreshDueAtMs = 0
    }

    onActiveFocusChanged: {
        if (!activeFocus && pendingRemoteRefresh) {
            if (remoteRefreshDeferTimer.running) {
                remoteRefreshDeferTimer.stop()
            }
            pendingRemoteRefresh = false
            _pendingRemoteRefreshDueAtMs = 0
            mergeBlocksFromStorage({ preserveFocus: false })
        }
    }

    Connections {
        target: DataStore

        function onPageContentChanged(changedPageId) {
            if (!changedPageId || changedPageId === "") return
            if (changedPageId !== pageId) return

            const now = Date.now()
            const echoWindowMs = root.realtimeSyncEnabled ? 800 : 2000
            if (lastSavedAtMs > 0 && (now - lastSavedAtMs) < echoWindowMs && DataStore) {
                const currentMarkdown = DataStore.getPageContentMarkdown(pageId) || ""
                if (currentMarkdown === lastSavedMarkdown) {
                    if (debugSyncUi) {
                        console.log("SYNCUI: BlockEditor ignore local echo pageId=", pageId,
                                    "realtime=", realtimeSyncEnabled,
                                    "dtSinceSave=", (now - lastSavedAtMs))
                    }
                    return
                }
            }

            if (!root.visible) {
                pendingRemoteRefresh = true
                return
            }

            const graceMs = root.realtimeSyncEnabled ? 350 : 1500
            const recentlyEdited = (now - lastLocalEditMs) < graceMs
            const shouldDefer = dirty || recentlyEdited

            if (shouldDefer) {
                pendingRemoteRefresh = true
                const waitMs = dirty ? 25 : Math.max(1, graceMs - (now - lastLocalEditMs))
                schedulePendingRemoteRefresh(waitMs)
                if (debugSyncUi) {
                    console.log("SYNCUI: BlockEditor defer remote refresh pageId=", pageId,
                                "realtime=", realtimeSyncEnabled,
                                "dirty=", dirty,
                                "recentlyEdited=", recentlyEdited,
                                "dt=", (now - lastLocalEditMs),
                                "waitMs=", waitMs)
                }
                return
            }

            const burstThresholdMs = root.realtimeSyncEnabled ? 10 : 500
            const inBurst = root._lastRemoteMergeMs > 0 && (now - root._lastRemoteMergeMs) < burstThresholdMs

            if (debugSyncUi) {
                console.log("SYNCUI: BlockEditor apply remote refresh pageId=", pageId,
                            "realtime=", realtimeSyncEnabled, "inBurst=", inBurst,
                            "activeFocus=", activeFocus, "dt=", (now - lastLocalEditMs))
            }

            if (inBurst) {
                root._remoteMergeScheduled = true
                remoteMergeCoalesceTimer.restart()
            } else {
                root._lastRemoteMergeMs = Date.now()
                mergeBlocksFromStorage()
            }
        }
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
    
    function scrollToBlock(blockId) {
        if (!blockId || blockId === "") return
        for (let i = 0; i < blockModel.count; i++) {
            if (blockModel.get(i).blockId === blockId) {
                revealSearchBlockIndex(i)
                break
            }
        }
    }
    
    BlockModel {
        id: blockModel
        objectName: "blockModel"
    }

    property alias blocksModel: blockModel

    // Scheme REPL cells (plan/scheme-repl.md): code blocks whose language is a REPL provider's fence. Sessions and transcripts
    // live in replController, output placements in replLayouts, both keyed by block ID, so they
    // survive delegate recreation and row moves. The controller's sessions belong to the page
    // instance (cursorTabId + pageId), not to this editor: a rebuilt editor for the same tab and
    // page adopts them (matched by cell position, as after a reload). They are released when
    // their block goes away, when the tab navigates to another page (here) and when the tab or
    // window closes (releaseReplSessions / SchemeReplController.releaseTab); nothing runs when a
    // page opens.
    readonly property alias replController: schemeRepl
    property var replLayouts: ({})
    property var _replCellOrder: []
    property string _replCellPageId: ""

    // Points the controller at this tab's current page and picks up the cell order it kept.
    function _adoptReplOwner() {
        const key = root.cursorTabId && root.pageId ? root.cursorTabId + "|" + root.pageId : ""
        if (key && schemeRepl.ownerKey !== key) {
            schemeRepl.ownerKey = key
            _replCellOrder = schemeRepl.cellOrder()
            _replCellPageId = root.pageId
        }
    }

    function releaseReplSessions() {
        schemeRepl.releaseAll()
        _replCellOrder = []
    }

    function replLayoutFor(cellId) {
        return cellId && replLayouts[cellId] ? replLayouts[cellId] : null
    }

    function setReplLayout(cellId, layout) {
        if (!cellId) return
        const next = Object.assign({}, replLayouts)
        next[cellId] = layout
        replLayouts = next
    }

    function replCellIds() {
        const ids = []
        for (let i = 0; i < blockModel.count; i++) {
            const row = blockModel.get(i)
            if (row.blockType === "code" && schemeRepl.isReplFence(row.language)) ids.push(row.blockId)
        }
        return ids
    }

    // Block ID -> language ("" for blocks that are not code), for ending the sessions of cells
    // whose language moved to another provider or to none.
    function replLanguages() {
        const map = ({})
        for (let i = 0; i < blockModel.count; i++) {
            const row = blockModel.get(i)
            if (row.blockId) map[row.blockId] = row.blockType === "code" ? (row.language || "") : ""
        }
        return map
    }

    // After a reload (Markdown stores no block IDs, so every block gets a new one), the n-th REPL
    // cell keeps the n-th cell's session when the count is unchanged. Otherwise, and for cells
    // that left the page, sessions are released.
    function syncReplCells(reloaded) {
        // An empty model is a page being (re)loaded, not a page without cells: keep the sessions.
        root._adoptReplOwner()
        if (blockModel.count === 0) return
        const ids = replCellIds()
        if (root.pageId !== root._replCellPageId) {
            // A page this editor has not seen: a new editor for a tab, or a page change whose
            // handler has not run. A rebuilt editor adopts the tab's surviving sessions here.
            schemeRepl.releaseAll()
            replLayouts = ({})
            root._adoptReplOwner()
            root._replCellPageId = root.pageId
        }
        if (reloaded && ids.length === root._replCellOrder.length) {
            const layouts = Object.assign({}, replLayouts)
            for (let i = 0; i < ids.length; i++) {
                const from = root._replCellOrder[i]
                if (from !== ids[i] && schemeRepl.renameCell(from, ids[i]) && layouts[from]) {
                    layouts[ids[i]] = layouts[from]
                    delete layouts[from]
                }
            }
            replLayouts = layouts
        }
        schemeRepl.reconcileProviders(replLanguages())
        schemeRepl.retainOnly(ids)
        schemeRepl.setCellOrder(ids)
        root._replCellOrder = ids
    }

    onCursorTabIdChanged: _adoptReplOwner()

    SchemeReplController {
        id: schemeRepl
        // External providers (packages' contributes.repls) come from the installed extensions.
        registry: root.extensionRegistry
        // The editor's properties are set by now: adopt the tab's sessions before anything runs.
        Component.onCompleted: root._adoptReplOwner()
    }

    Timer {
        id: replCellSyncTimer
        interval: 250
        repeat: false
        onTriggered: root.syncReplCells(false)
    }

    Connections {
        target: blockModel
        function onModelReset() { root.syncReplCells(true) }
        function onRowsInserted() { replCellSyncTimer.restart() }
        function onRowsRemoved() { replCellSyncTimer.restart() }
        function onDataChanged() { replCellSyncTimer.restart() }
    }

    property int searchHighlightBlockIndex: -1

    Timer {
        id: searchHighlightClearTimer
        interval: 1500
        onTriggered: root.searchHighlightBlockIndex = -1
    }

    property real keyboardTopYOverride: NaN

    function windowHeight() {
        if (root.Window && root.Window.height > 0) return root.Window.height
        if (root.parent && root.parent.height > 0) return root.parent.height
        return root.height
    }

    function keyboardHeightInWindow() {
        const winH = windowHeight()
        if (!isNaN(root.keyboardTopYOverride)) {
            return Math.max(0, Math.min(winH, winH - root.keyboardTopYOverride))
        }
        const kb = Qt.inputMethod.keyboardRectangle
        const kbUsable = kb && kb.height > 0 && (Qt.inputMethod.visible || AndroidUtils.isAndroid() || PlatformInfo.os === "ios")
        if (!kbUsable) return 0
        return Math.max(0, Math.min(winH, kb.height))
    }

    function keyboardTopYInWindow() {
        const winH = windowHeight()
        return winH - keyboardHeightInWindow()
    }

    readonly property real keyboardInset: keyboardHeightInWindow()
    readonly property var tableScrollViewport: flickable
    readonly property real tableNavigationHeight: Math.max(48, flickable.height - keyboardInset)

    Connections {
        target: Qt.inputMethod
        function onVisibleChanged() { root.scheduleEnsureFocusedCursorVisible() }
        function onKeyboardRectangleChanged() { root.scheduleEnsureFocusedCursorVisible() }
    }

    Timer {
        id: cursorRevealTimer
        interval: 0
        repeat: false
        onTriggered: root.ensureFocusedCursorVisible()
    }

    function scheduleEnsureFocusedCursorVisible() {
        const item = currentBlockIndex >= 0 ? blockRepeater.itemAt(currentBlockIndex) : null
        if (item && item.blockControl && item.blockControl.suppressCursorReveal) return
        cursorRevealTimer.restart()
    }

    function clampContentY(y) {
        return Math.max(0, Math.min(y, flickable.contentHeight - flickable.height))
    }

    function ensureFocusedCursorVisible() {
        if (root.selectionDragging || root.blockRangeSelecting || root.reorderDragging) return
        if (flickable.dragging || flickable.flicking) return
        if (root.currentBlockIndex < 0 || root.currentBlockIndex >= blockRepeater.count) return

        const block = blockRepeater.itemAt(root.currentBlockIndex)
        if (!block || !block.textControl || !("cursorRectangle" in block.textControl)) return
        if (block.blockControl && block.blockControl.suppressCursorReveal) return

        const textControl = block.blockControl && block.blockControl.cursorRevealControl
                          ? block.blockControl.cursorRevealControl : block.textControl
        const cursor = textControl.cursorRectangle
        const cursorHalfH = cursor.height * 0.5

        function clamp(v, lo, hi) { return Math.max(lo, Math.min(v, hi)) }

        // Mobile: do math in global coordinates because Android's window-panning can make
        // window/scene-relative math lie about what is actually visible on-screen.
        if (AndroidUtils.isAndroid() || PlatformInfo.os === "ios") {
            if (!("mapToGlobal" in textControl) || !("mapToGlobal" in flickable)) return

            const cursorGlobal = textControl.mapToGlobal(cursor.x, cursor.y)
            const cursorTopGlobal = cursorGlobal.y
            const cursorBottomGlobal = cursorGlobal.y + cursor.height

            const viewportTopGlobal = flickable.mapToGlobal(0, 0).y
            const viewportBottomGlobal = viewportTopGlobal + flickable.height

            const kb = Qt.inputMethod.keyboardRectangle
            const kbActive = kb && kb.height > 0 && (Qt.inputMethod.visible || AndroidUtils.isAndroid() || PlatformInfo.os === "ios")
            const kbTopGlobal = kbActive ? (kb.y > 0 ? kb.y : (Screen.height - kb.height)) : viewportBottomGlobal
            const visibleBottomGlobal = Math.min(viewportBottomGlobal, kbTopGlobal)
            const visibleHeightGlobal = Math.max(0, visibleBottomGlobal - viewportTopGlobal)
            if (visibleHeightGlobal <= 0) return

            const margin = ThemeManager.spacingMedium
            const visibleTopWithMargin = viewportTopGlobal + margin
            const visibleBottomWithMargin = visibleBottomGlobal - margin
            const cursorFullyVisible = cursorTopGlobal >= visibleTopWithMargin && cursorBottomGlobal <= visibleBottomWithMargin
            if (cursorFullyVisible) return

            const minCenter = margin + cursorHalfH
            const maxCenter = Math.max(minCenter, visibleHeightGlobal - margin - cursorHalfH)
            const desiredCenterInViewport = clamp(visibleHeightGlobal * 0.4, minCenter, maxCenter)
            const desiredCenterGlobal = viewportTopGlobal + desiredCenterInViewport
            const cursorCenterGlobal = (cursorTopGlobal + cursorBottomGlobal) * 0.5

            // Positive delta => cursor is too low => scroll down (increase contentY).
            let dy = cursorCenterGlobal - desiredCenterGlobal

            // Ensure it ends up fully visible even when the center target is constrained.
            const projectedTop = cursorTopGlobal - dy
            const projectedBottom = cursorBottomGlobal - dy
            if (projectedBottom > visibleBottomWithMargin) {
                dy += projectedBottom - visibleBottomWithMargin
            } else if (projectedTop < visibleTopWithMargin) {
                dy -= visibleTopWithMargin - projectedTop
            }

            flickable.contentY = clampContentY(flickable.contentY + dy)
            return
        }

        const flickableTopInWindow = flickable.mapToItem(null, 0, 0).y
        const flickableBottomInWindow = flickableTopInWindow + flickable.height
        const margin = ThemeManager.spacingMedium
        const visibleTopInWindow = Math.max(0, flickableTopInWindow)
        const visibleBottomInWindow = Math.min(flickableBottomInWindow, root.keyboardTopYInWindow())
        const visibleViewportHeight = Math.max(0, visibleBottomInWindow - visibleTopInWindow)
        if (visibleViewportHeight <= 0) return

        const cutTop = Math.max(0, visibleTopInWindow - flickableTopInWindow)
        const visibleTopYInContent = flickable.contentY + cutTop
        const visibleBottomYInContent = visibleTopYInContent + visibleViewportHeight

        const cursorTopLeftInContent = textControl.mapToItem(flickable.contentItem, cursor.x, cursor.y)
        const regionTop = cursorTopLeftInContent.y
        const regionBottom = cursorTopLeftInContent.y + cursor.height

        const visibleTopWithMargin = visibleTopYInContent + margin
        const visibleBottomWithMargin = visibleBottomYInContent - margin
        const cursorFullyVisible = regionTop >= visibleTopWithMargin && regionBottom <= visibleBottomWithMargin
        if (cursorFullyVisible) return

        const minCenter = margin + cursorHalfH
        const maxCenter = Math.max(minCenter, visibleViewportHeight - margin - cursorHalfH)
        const desiredCenter = Math.max(minCenter, Math.min(maxCenter, visibleViewportHeight * 0.4))

        let desiredVisibleTopY = ScrollMath.contentYToPlaceRegionCenter(regionTop, regionBottom, desiredCenter)
        desiredVisibleTopY = ScrollMath.contentYToRevealRegion(desiredVisibleTopY,
                                                              regionTop,
                                                              regionBottom,
                                                              visibleViewportHeight,
                                                              margin,
                                                              margin)
        flickable.contentY = clampContentY(desiredVisibleTopY - cutTop)
    }

    function scrollToBlockIndex(idx) {
        if (idx < 0 || idx >= blockRepeater.count) return
        const item = blockRepeater.itemAt(idx)
        if (!item) return
        const y = item.mapToItem(flickable.contentItem, 0, 0).y
        const desired = y - (flickable.height - item.height) * 0.5
        flickable.contentY = clampContentY(desired)
    }

    function revealSearchBlockIndex(idx) {
        if (idx < 0) return
        scrollToBlockIndex(idx)
        root.searchHighlightBlockIndex = idx
        searchHighlightClearTimer.restart()
    }

    function focusSearchResult(blockId, blockIndex) {
        let idx = blockIndex === undefined ? -1 : blockIndex
        if (idx < 0 && blockId && blockId !== "") {
            for (let i = 0; i < blockModel.count; i++) {
                if (blockModel.get(i).blockId === blockId) {
                    idx = i
                    break
                }
            }
        }
        if (idx < 0) {
            focusContent()
            scheduleEnsureFocusedCursorVisible()
            return
        }
        revealSearchBlockIndex(idx)
        focusBlockAtDeferred(idx, 0)
        scheduleEnsureFocusedCursorVisible()
    }

    function focusDocumentEnd() {
        if (blockRepeater.count <= 0) return
        const idx = blockRepeater.count - 1
        scrollToBlockIndex(idx)
        focusBlockAtDeferred(idx, -1)
        scheduleEnsureFocusedCursorVisible()
    }

    function focusDocumentStart() {
        if (blockRepeater.count <= 0) return
        flickable.contentY = 0
        focusBlockAtDeferred(0, 0)
        scheduleEnsureFocusedCursorVisible()
    }

    function currentFocusSnapshot() {
        const idx = root.currentBlockIndex
        if (idx < 0 || idx >= blockRepeater.count) return { index: -1, pos: -1 }
        const item = blockRepeater.itemAt(idx)
        if (!item || !item.textControl || !("cursorPosition" in item.textControl)) return { index: idx, pos: -1 }
        return { index: idx, pos: item.textControl.cursorPosition }
    }

    function beginTypingMacro(blockIndex, startPos) {
        if (typingMacroActive && typingMacroBlockIndex === blockIndex) return
        finalizeTypingMacro()
        typingMacroActive = true
        typingMacroBlockIndex = blockIndex
        typingMacroStartPos = startPos
        typingMacroEndPos = startPos
        blockModel.beginUndoMacro("Typing")
        typingMacroTimer.restart()
    }

    function recordTypingEdit(blockIndex, oldContent, newContent, cursorPos, selStart, selEnd) {
        const oldLen = (oldContent || "").length
        const newLen = (newContent || "").length

        const a = (selStart === undefined || selStart < 0) ? -1 : selStart
        const b = (selEnd === undefined || selEnd < 0) ? -1 : selEnd
        const hasSelection = (a >= 0 && b >= 0 && a !== b)
        const selectionStart = hasSelection ? Math.min(a, b) : -1

        let startPos = 0
        if (hasSelection) {
            startPos = selectionStart
        } else {
            const delta = Math.max(0, newLen - oldLen)
            startPos = Math.max(0, (cursorPos || 0) - delta)
        }

        beginTypingMacro(blockIndex, startPos)
        typingMacroEndPos = Math.max(0, cursorPos || 0)
        typingMacroTimer.restart()
    }

    function finalizeTypingMacro() {
        if (!typingMacroActive) return
        typingMacroActive = false
        typingMacroTimer.stop()
        blockModel.endUndoMacro()
        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1
        cursorUndoStack.push({
            kind: "Typing",
            undoIndexAfter: undoIndex,
            beforeIndex: typingMacroBlockIndex,
            beforePos: typingMacroStartPos,
            afterIndex: typingMacroBlockIndex,
            afterPos: typingMacroEndPos
        })
        cursorRedoStack = []
        typingMacroBlockIndex = -1
        typingMacroStartPos = -1
        typingMacroEndPos = -1
    }

    function pageNavigate(direction) {
        const viewH = flickable.height - root.keyboardInset
        const step = Math.max(48, viewH * 0.85)

        // Move in content space first, then place caret near the same viewport Y.
        // This avoids getting "stuck" on repeated PageDown at the same cursor hit.
        const focused = (root.currentBlockIndex >= 0 && root.currentBlockIndex < blockRepeater.count)
            ? blockRepeater.itemAt(root.currentBlockIndex)
            : null
        const tc = focused && focused.textControl ? focused.textControl : null
        const prevContentY = flickable.contentY
        const nextContentY = clampContentY(prevContentY + (direction >= 0 ? step : -step))
        flickable.contentY = nextContentY

        if (!tc || !("cursorRectangle" in tc)) return

        const rect = tc.cursorRectangle
        const p = tc.mapToItem(root, rect.x, rect.y + rect.height * 0.5)
        const anchorY = Math.max(0, Math.min(flickable.height - root.keyboardInset - 1, p.y))
        const hit = blockTextControlAtEditorPoint(Qt.point(p.x, anchorY))
        if (!hit || hit.index < 0) return

        focusBlockAt(hit.index, hit.pos)
        // If scrolling had no effect, still keep cursor visible in-place.
        if (nextContentY === prevContentY) {
            scheduleEnsureFocusedCursorVisible()
            return
        }
        scheduleEnsureFocusedCursorVisible()
    }

    function handleEditorKeyEvent(event) {
        const mod = event.modifiers
        const ctrl = (mod & Qt.ControlModifier) || (mod & Qt.MetaModifier)

        if (ctrl && event.key === Qt.Key_X && hasCrossBlockSelection) {
            event.accepted = true
            cutCrossBlockSelectionToClipboard()
            return true
        }

        if (ctrl && event.key === Qt.Key_C && hasCrossBlockSelection) {
            event.accepted = true
            copyCrossBlockSelectionToClipboard()
            return true
        }

        if (ctrl && event.key === Qt.Key_A && !(mod & Qt.AltModifier) &&
            ((mod & Qt.ShiftModifier) || shouldSelectAllBlocksOnCtrlA())) {
            event.accepted = selectAllBlocks()
            return event.accepted
        }

        if ((mod & Qt.AltModifier) &&
            !(mod & (Qt.ControlModifier | Qt.ShiftModifier | Qt.MetaModifier)) &&
            (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
            const direction = event.key === Qt.Key_Up ? -1 : 1
            if (moveCurrentBlockByShortcut(direction)) {
                event.accepted = true
                return true
            }
        }

        if (event.key === Qt.Key_Menu ||
            (event.key === Qt.Key_F10 && (mod & Qt.ShiftModifier))) {
            event.accepted = openTextContextMenuForFocusedBlock()
            return event.accepted
        }

        if ((mod & Qt.ShiftModifier) && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
            const direction = event.key === Qt.Key_Up ? -1 : 1
            if (shouldHandleShiftArrowAsBlockSelection(direction)) {
                event.accepted = true
                keyboardExtendSelection(direction)
                return true
            }
            if (shouldHandleShiftArrowAsSingleLineSelection()) {
                event.accepted = true
                keyboardSelectSingleLineBoundary(direction)
                return true
            }
            return false
        }

        if (ctrl && event.key === Qt.Key_Z) {
            event.accepted = true
            if (mod & Qt.ShiftModifier) root.performRedo()
            else root.performUndo()
            return true
        }
        if (ctrl && event.key === Qt.Key_Y) {
            event.accepted = true
            root.performRedo()
            return true
        }
        if (ctrl && event.key === Qt.Key_End) {
            event.accepted = true
            if (mod & Qt.ShiftModifier) keyboardSelectDocumentBoundary(1)
            else focusDocumentEnd()
            return true
        }
        if (ctrl && event.key === Qt.Key_Home) {
            event.accepted = true
            if (mod & Qt.ShiftModifier) keyboardSelectDocumentBoundary(-1)
            else focusDocumentStart()
            return true
        }
        if (event.key === Qt.Key_PageDown) {
            event.accepted = true
            pageNavigate(1)
            return true
        }
        if (event.key === Qt.Key_PageUp) {
            event.accepted = true
            pageNavigate(-1)
            return true
        }
        if (isPlainArrowNavigationModifier(mod) && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
            const state = activeCursorTargetState()
            const nav = adjacentBlockNavigation(currentBlockIndex,
                                                event.key,
                                                state.cursorPosition,
                                                state.target && ("text" in state.target) ? (state.target.text || "").length : 0)
            if (nav && nav.handled) {
                event.accepted = true
                if (nav.targetTitle) focusTitleAtEnd()
                else focusBlockAt(nav.targetIndex, nav.targetPos)
                return true
            }
        }
        if ((event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) && hasCrossBlockSelection) {
            event.accepted = true
            deleteCrossBlockSelection()
            return true
        }
        if (event.key === Qt.Key_Backspace && mod === 0 && convertFocusedPopulatedTodoToParagraphAtStart()) {
            event.accepted = true
            return true
        }
        if (event.key === Qt.Key_Backspace && mod === 0 && deleteUnmergeableBlockAtStart()) {
            event.accepted = true
            return true
        }
        if (event.key === Qt.Key_Backspace && mod === 0 && mergeFocusedBlockIntoPreviousAtStart()) {
            event.accepted = true
            return true
        }
        return false
    }

    function isTextMergeableBlockType(type) {
        const t = type || "paragraph"
        return t === "paragraph" ||
            t === "heading" ||
            t === "todo" ||
            t === "quote" ||
            t === "toggle" ||
            t === "code" ||
            t === "bulleted" ||
            t === "numbered"
    }

    function activeTextBlockCursorState() {
        for (let i = 0; i < blockRepeater.count; i++) {
            const item = blockRepeater.itemAt(i)
            const tc = item && item.textControl ? item.textControl : null
            if (!tc || !tc.activeFocus || !("cursorPosition" in tc)) continue
            const start = ("selectionStart" in tc) ? tc.selectionStart : tc.cursorPosition
            const end = ("selectionEnd" in tc) ? tc.selectionEnd : tc.cursorPosition
            return {
                target: tc,
                index: i,
                cursorPosition: tc.cursorPosition,
                selectionStart: start,
                selectionEnd: end,
            }
        }
        return { target: null, index: -1, cursorPosition: -1, selectionStart: -1, selectionEnd: -1 }
    }

    function mergeFocusedBlockIntoPreviousAtStart() {
        const state = activeTextBlockCursorState()
        if (state.index <= 0 || state.cursorPosition !== 0) return false
        if (state.selectionStart !== state.selectionEnd) return false
        return mergeBlockIntoPrevious(state.index)
    }

    function convertFocusedPopulatedTodoToParagraphAtStart() {
        const state = activeTextBlockCursorState()
        if (state.index < 0 || state.cursorPosition !== 0) return false
        if (state.selectionStart !== state.selectionEnd) return false

        const row = blockModel.get(state.index)
        if (!row || row.blockType !== "todo") return false
        if ((row.content || "").length === 0) return false

        return convertTodoToParagraphAt(state.index, 0)
    }

    // A toggle with a body (such as a chat reply's reasoning) can't merge, so Backspace at the
    // start of its summary, or at the start of the block below it, deletes the toggle instead.
    // A calendar can't merge either, so Backspace at the start of the block below deletes it.
    function deleteUnmergeableBlockAtStart() {
        const state = activeTextBlockCursorState()
        if (state.index < 0 || state.cursorPosition !== 0) return false
        if (state.selectionStart !== state.selectionEnd) return false
        if (isToggleWithBodyAt(state.index)) {
            deleteBlockAndFocusAt(state.index)
            return true
        }
        // An empty block below is deleted itself (backspaceOnEmpty), as before.
        const empty = !state.target || !("text" in state.target) || (state.target.text || "") === ""
        if (!empty && state.index > 0 && isDeletedFromBlockBelow(state.index - 1)) {
            deleteBlockAndFocusAt(state.index - 1, state.index - 1, 0)
            return true
        }
        return false
    }

    function isDeletedFromBlockBelow(blockIndex) {
        const row = blockModel.get(blockIndex)
        return isToggleWithBodyAt(blockIndex) || (!!row && row.blockType === "calendar")
    }

    function isToggleWithBodyAt(blockIndex) {
        const row = blockModel.get(blockIndex)
        return !!row && row.blockType === "toggle" && ToggleContent.hasBody(row.content)
    }

    // Deletes a block (undoable). Focus goes to focusIndex/focusPos after the removal, or by
    // default to the end of the block above (the start of the next block when it was first).
    function deleteBlockAndFocusAt(blockIndex, focusIndex, focusPos) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        finalizeTypingMacro()
        const defaultIndex = blockIndex > 0 ? blockIndex - 1 : 0
        const targetIndex = focusIndex === undefined ? defaultIndex : focusIndex
        const targetPos = focusPos === undefined ? (blockIndex > 0 ? -1 : 0) : focusPos
        deleteBlockAt(blockIndex, false)
        currentBlockIndex = Math.max(0, Math.min(targetIndex, blockModel.count - 1))
        focusTimer.targetIndex = currentBlockIndex
        focusTimer.targetCursorPos = targetPos
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
    }

    function mergeBlockIntoPrevious(blockIndex) {
        if (blockIndex <= 0 || blockIndex >= blockModel.count) return false
        const previous = blockModel.get(blockIndex - 1)
        const current = blockModel.get(blockIndex)
        if (!previous || !current) return false
        if (!isTextMergeableBlockType(previous.blockType) || !isTextMergeableBlockType(current.blockType)) return false
        // Merging would run text into a toggle's hidden body.
        if ((previous.blockType === "toggle" && ToggleContent.hasBody(previous.content))
                || (current.blockType === "toggle" && ToggleContent.hasBody(current.content))) return false

        finalizeTypingMacro()
        const previousContent = previous.content || ""
        const currentContent = current.content || ""
        const focusPos = previousContent.length

        blockModel.beginUndoMacro("Merge blocks")
        blockModel.setProperty(blockIndex - 1, "content", previousContent + currentContent)
        blockModel.remove(blockIndex)
        blockModel.endUndoMacro()

        scheduleAutosave()
        focusTimer.targetIndex = blockIndex - 1
        focusTimer.targetCursorPos = focusPos
        focusTimer.attemptsRemaining = 10
        focusTimer.start()
        return true
    }

    function isPlainArrowNavigationModifier(modifiers) {
        const navigationBlockingModifiers =
            Qt.ShiftModifier |
            Qt.ControlModifier |
            Qt.AltModifier |
            Qt.MetaModifier
        return (modifiers & navigationBlockingModifiers) === 0
    }

    function shouldHandleShiftArrowAsBlockSelection(direction) {
        if (hasCrossBlockSelection) return true

        const state = activeCursorTargetState()
        const tc = state.target
        if (!tc || !("cursorPosition" in tc) || !("selectionStart" in tc) || !("selectionEnd" in tc)) {
            return false
        }

        const textLen = ("text" in tc) ? (tc.text || "").length : 0
        // Nothing to select within an empty or non-text block (e.g. an image), so extend across blocks.
        if (textLen === 0) return true
        const a = Math.max(0, Math.min(tc.selectionStart, tc.selectionEnd))
        const b = Math.max(0, Math.max(tc.selectionStart, tc.selectionEnd))
        if (a === b) return false

        if (direction < 0) {
            return a <= 0
        }
        return b >= textLen
    }

    function shouldHandleShiftArrowAsSingleLineSelection() {
        const state = activeCursorTargetState()
        const tc = state.target
        if (!tc || !("text" in tc) || !("selectionStart" in tc) || !("selectionEnd" in tc)) return false
        if (tc.selectionStart !== tc.selectionEnd) return false
        return (tc.text || "").indexOf("\n") < 0
    }

    function keyboardSelectSingleLineBoundary(direction) {
        finalizeTypingMacro()

        const state = activeCursorTargetState()
        const tc = state.target
        if (!tc || !("cursorPosition" in tc) || !("text" in tc) || !("select" in tc)) return

        const textLen = (tc.text || "").length
        const cursorPos = Math.max(0, Math.min(tc.cursorPosition, textLen))
        const boundary = direction < 0 ? 0 : textLen
        tc.select(cursorPos, boundary)
        keyboardSelecting = true
        keyboardSelectionGuardTimer.restart()
        scheduleEnsureFocusedCursorVisible()
    }

    function keyboardSelectDocumentBoundary(direction) {
        finalizeTypingMacro()
        const state = activeCursorTargetState()
        const tc = state.target
        if (!tc || currentBlockIndex < 0 || blockRepeater.count <= 0) return
        if (selectionAnchorBlockIndex < 0) {
            selectionAnchorBlockIndex = currentBlockIndex
            selectionAnchorPos = tc.selectionStart !== tc.selectionEnd
                ? (tc.cursorPosition === tc.selectionStart ? tc.selectionEnd : tc.selectionStart)
                : tc.cursorPosition
        }
        const index = direction < 0 ? 0 : blockRepeater.count - 1
        const item = blockRepeater.itemAt(index)
        const edgeControl = ensureBlockTextControl(item)
        const pos = direction < 0 ? 0 : (edgeControl ? (edgeControl.text || "").length : 0)
        keyboardSelecting = true
        keyboardSelectionGuardTimer.restart()
        selectionFocusBlockIndex = index
        selectionFocusPos = pos
        currentBlockIndex = index
        focusBlockAt(index, pos)
        applyCrossBlockSelection()
        scheduleEnsureFocusedCursorVisible()
    }

    function keyboardExtendSelection(direction) {
        finalizeTypingMacro()

        const count = blockRepeater.count
        if (count <= 0) return

        const caretIndex = selectionFocusBlockIndex >= 0 ? selectionFocusBlockIndex : currentBlockIndex
        if (caretIndex < 0 || caretIndex >= count) return

        const caretItem = blockRepeater.itemAt(caretIndex)
        const tc = caretItem && caretItem.textControl ? caretItem.textControl : null
        if (!tc || !("cursorPosition" in tc) || !("positionToRectangle" in tc) || !("positionAt" in tc)) return

        const textLen = (tc.text || "").length
        const hasTextSelection = ("selectionStart" in tc) && ("selectionEnd" in tc) && tc.selectionStart !== tc.selectionEnd
        const selectedStart = hasTextSelection ? Math.max(0, Math.min(tc.selectionStart, tc.selectionEnd)) : -1
        const selectedEnd = hasTextSelection ? Math.max(0, Math.max(tc.selectionStart, tc.selectionEnd)) : -1
        const caretPos = selectionFocusPos >= 0
            ? selectionFocusPos
            : (hasTextSelection ? (direction < 0 ? selectedStart : selectedEnd) : tc.cursorPosition)

        const selectionEmpty = selectionAnchorBlockIndex < 0 || selectionFocusBlockIndex < 0
        if (selectionEmpty) {
            selectionAnchorBlockIndex = caretIndex
            selectionFocusBlockIndex = caretIndex
            selectionAnchorPos = hasTextSelection ? (direction < 0 ? selectedEnd : selectedStart) : caretPos
            selectionFocusPos = caretPos
        }

        let nextIndex = caretIndex
        let nextPos = caretPos
        const extendFromExistingTextSelection = hasTextSelection || textLen === 0

        if (direction < 0) {
            if (selectionEmpty && !extendFromExistingTextSelection) {
                nextPos = 0
            } else if (caretIndex > 0) {
                nextIndex = caretIndex - 1
                nextPos = 0
            } else {
                nextPos = 0
            }
        } else {
            if (selectionEmpty && !extendFromExistingTextSelection) {
                nextPos = textLen
            } else if (caretIndex < (count - 1)) {
                nextIndex = caretIndex + 1
                nextPos = 1e9
            } else {
                nextPos = textLen
            }
        }

        keyboardSelecting = true
        keyboardSelectionGuardTimer.restart()
        selectionFocusBlockIndex = nextIndex
        selectionFocusPos = nextPos
        currentBlockIndex = nextIndex
        focusBlockAt(nextIndex, nextPos >= 1e9 ? -1 : nextPos)
        applyCrossBlockSelection()
        scheduleEnsureFocusedCursorVisible()
    }

    function performUndo() {
        finalizeTypingMacro()

        if (focusTimer && focusTimer.running) focusTimer.stop()
        const snap = currentFocusSnapshot()
        const text = blockModel.undoText ? blockModel.undoText() : ""
        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1

        let cursorOp = null
        if (undoIndex >= 0 && cursorUndoStack.length > 0) {
            for (let i = cursorUndoStack.length - 1; i >= 0; i--) {
                const entry = cursorUndoStack[i]
                if (entry && entry.undoIndexAfter === undoIndex) {
                    cursorOp = entry
                    cursorUndoStack.splice(i, 1)
                    cursorRedoStack.push(entry)
                    break
                }
            }
        }
        if (!cursorOp && text && cursorUndoStack.length > 0 && cursorUndoStack[cursorUndoStack.length - 1].kind === text) {
            cursorOp = cursorUndoStack.pop()
            cursorRedoStack.push(cursorOp)
        }

        blockModel.undo()

        const targetIndex = cursorOp ? cursorOp.beforeIndex : snap.index
        const targetPos = cursorOp ? cursorOp.beforePos : snap.pos
        if (targetIndex >= 0) {
            scheduleLater(() => root.focusBlockAtDeferred(targetIndex, targetPos))
        }
    }

    function performRedo() {
        finalizeTypingMacro()

        if (focusTimer && focusTimer.running) focusTimer.stop()
        const snap = currentFocusSnapshot()
        const text = blockModel.redoText ? blockModel.redoText() : ""
        const undoIndex = blockModel.undoIndex ? blockModel.undoIndex() : -1
        const redoTarget = undoIndex >= 0 ? undoIndex + 1 : -1

        let cursorOp = null
        if (redoTarget >= 0 && cursorRedoStack.length > 0) {
            for (let i = cursorRedoStack.length - 1; i >= 0; i--) {
                const entry = cursorRedoStack[i]
                if (entry && entry.undoIndexAfter === redoTarget) {
                    cursorOp = entry
                    cursorRedoStack.splice(i, 1)
                    cursorUndoStack.push(entry)
                    break
                }
            }
        }
        if (!cursorOp && text && cursorRedoStack.length > 0 && cursorRedoStack[cursorRedoStack.length - 1].kind === text) {
            cursorOp = cursorRedoStack.pop()
            cursorUndoStack.push(cursorOp)
        }

        blockModel.redo()

        const targetIndex = cursorOp ? cursorOp.afterIndex : snap.index
        const targetPos = cursorOp ? cursorOp.afterPos : snap.pos
        if (targetIndex >= 0) {
            scheduleLater(() => root.focusBlockAtDeferred(targetIndex, targetPos))
        }
    }

        Item {
            id: formatBarWrap
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            z: 100
            height: formatBar.visible
                ? formatBarContainer.y + formatBarContainer.height + ThemeManager.spacingTiny
                : 0

	        Item {
	            id: formatBarContainer
                readonly property int desktopLeftInset: Math.max(ThemeManager.spacingMedium, root.topLeftReservedWidth)
                readonly property int desktopRightInset: Math.max(ThemeManager.spacingMedium, root.topRightReservedWidth)
                readonly property int desktopAvailableWidth: Math.max(220,
                                                                      parent.width - desktopLeftInset - desktopRightInset)
                readonly property real desktopCenterX: desktopLeftInset + desktopAvailableWidth / 2
	            width: {
	                if (AndroidUtils.isAndroid() || PlatformInfo.os === "ios") {
	                    return parent.width - ThemeManager.spacingSmall * 2
	                }
	                const available = Math.max(220,
                                               Math.min(desktopAvailableWidth,
                                                        parent.width - ThemeManager.spacingXXLarge * 2))
	                const base = Math.min(ThemeManager.editorMaxWidth, available)
	                const natural = Math.min(available, Math.ceil(formatBar.implicitWidth || 0))
	                const expanded = Math.max(base, natural)
	                return expanded
	            }
                x: {
                    if (AndroidUtils.isAndroid() || PlatformInfo.os === "ios") {
                        return ThemeManager.spacingSmall
                    }
                    return Math.round(desktopCenterX - width / 2)
                }
	            anchors.top: parent.top
	            anchors.topMargin: ThemeManager.spacingTiny
	            height: formatBar.implicitHeight

            InlineFormatBar {
                id: formatBar
                objectName: "blockEditorInlineFormatBar"
                anchors.left: parent.left
                anchors.right: parent.right

	                getState: function() {
	                    const idx = root.currentBlockIndex
	                    if (idx < 0 || idx >= blockRepeater.count) return null
	                    const item = blockRepeater.itemAt(idx)
	                    const tc = item && item.textControl ? item.textControl : null
	                    const bc = item && item.blockControl ? item.blockControl : null
	                    if (!tc) return null
	                    return {
	                        text: tc.text || "",
	                        selectionStart: ("selectionStart" in tc) ? tc.selectionStart : -1,
	                        selectionEnd: ("selectionEnd" in tc) ? tc.selectionEnd : -1,
	                        cursorPosition: ("cursorPosition" in tc) ? tc.cursorPosition : 0,
	                        runs: (bc && ("inlineRuns" in bc)) ? (bc.inlineRuns || []) : [],
	                        typingAttrs: (bc && ("typingAttrs" in bc)) ? (bc.typingAttrs || ({})) : ({})
	                    }
	                }

	                applyState: function(result) {
	                    const idx = root.currentBlockIndex
	                    if (idx < 0 || idx >= blockModel.count) return
	                    const itemNow = blockRepeater.itemAt(idx)
	                    const bcNow = itemNow && itemNow.blockControl ? itemNow.blockControl : null
	                    const tcNow = itemNow && itemNow.textControl ? itemNow.textControl : null

	                    const beforeText = tcNow ? (tcNow.text || "") : ""
	                    const beforeRuns = (bcNow && ("inlineRuns" in bcNow)) ? (bcNow.inlineRuns || []) : []
	                    const beforeTyping = (bcNow && ("typingAttrs" in bcNow)) ? (bcNow.typingAttrs || ({})) : ({})

                        if (bcNow && ("applyInlineFormatState" in bcNow)) {
                            bcNow.applyInlineFormatState(result)
                            return
                        }

	                    const nextText = (result && ("text" in result)) ? (result.text || "") : beforeText
	                    const focusTarget = (result && ("focusTarget" in result)) ? (result.focusTarget || "") : ""
	                    const nextTyping = (result && ("typingAttrs" in result)) ? (result.typingAttrs || ({})) : beforeTyping
	                    let nextRuns = (result && ("runs" in result)) ? (result.runs || []) : null

	                    if (!nextRuns) {
	                        const cursorForReconcile = (result && ("cursorPosition" in result)) ? result.cursorPosition : (tcNow && ("cursorPosition" in tcNow) ? tcNow.cursorPosition : 0)
	                        const reconciled = InlineRichText.reconcileTextChange(beforeText,
	                                                                             nextText,
	                                                                             beforeRuns,
	                                                                             beforeTyping,
	                                                                             cursorForReconcile)
	                        nextRuns = reconciled && ("runs" in reconciled) ? (reconciled.runs || []) : beforeRuns
	                    }

	                    const markup = InlineRichText.serialize(nextText, nextRuns)
	
	                    blockModel.beginUndoMacro("Format")
	                    blockModel.setProperty(idx, "content", markup)
	                    blockModel.endUndoMacro()
	                    root.scheduleAutosave()

	                    if (bcNow && ("inlineRuns" in bcNow)) bcNow.inlineRuns = nextRuns
	                    if (bcNow && ("typingAttrs" in bcNow)) bcNow.typingAttrs = nextTyping
	
	                    scheduleLater(() => {
	                        const tc = ensureBlockTextControl(blockRepeater.itemAt(idx))
	                        if (!tc) return
	                        if (focusTarget !== "toolbar") {
	                            tc.forceActiveFocus()
	                        }
	
	                        const cursor = (result && ("cursorPosition" in result)) ? result.cursorPosition : -1
	                        if (cursor >= 0 && ("cursorPosition" in tc)) tc.cursorPosition = cursor
	
	                        const a = (result && ("selectionStart" in result)) ? result.selectionStart : -1
	                        const b = (result && ("selectionEnd" in result)) ? result.selectionEnd : -1
	                        if (a >= 0 && b >= 0 && ("select" in tc)) tc.select(a, b)
	                    })
	                }
	            }
        }
    }
    
    Flickable {
        id: flickable
        objectName: "blockEditorFlickable"
        
        anchors.fill: parent
        anchors.topMargin: formatBarWrap.height
        anchors.bottomMargin: bottomStatsBar.visible ? bottomStatsBar.height : 0
        contentWidth: width
        contentHeight: contentColumn.height + 200
        clip: true

        property real debugLoadTraceLastContentY: 0
        onContentYChanged: {
            if (root.debugLoadTraceStartMs <= 0 || Math.abs(contentY - debugLoadTraceLastContentY) < 40) return
            root.logLoadTrace("contentY", { previousContentY: Math.round(debugLoadTraceLastContentY) })
            debugLoadTraceLastContentY = contentY
        }
        interactive: !(root.selectionDragging || root.reorderDragging)
        
        ScrollBar.vertical: ScrollBar {
            objectName: "blockEditorScrollBar"
            policy: ScrollBar.AsNeeded
        }

        WheelHandler {
            enabled: root.selectionDragging || root.blockRangeSelecting || root.reorderDragging
            target: null
            acceptedDevices: PointerDevice.Mouse

            function wheelPixels(wheel) {
                if (!wheel) return 0
                if (wheel.pixelDelta && wheel.pixelDelta.y !== 0) return wheel.pixelDelta.y
                if (wheel.angleDelta && wheel.angleDelta.y !== 0) return (wheel.angleDelta.y / 120) * 80
                return 0
            }

            onWheel: function(wheel) {
                const dy = wheelPixels(wheel)
                if (dy === 0) return
                flickable.contentY = clampContentY(flickable.contentY - dy)
                wheel.accepted = true

                if (root.selectionDragging) {
                    root.updateCrossBlockSelection(root.lastSelectionPoint, { autoscroll: false })
                } else if (root.blockRangeSelecting) {
                    root.updateBlockRangeSelectionByEditorY(root.lastSelectionPoint.y, { autoscroll: false })
                } else if (root.reorderDragging) {
                    root.updateReorderBlockByEditorY(root.lastReorderPoint.y)
                }
            }
        }
        
        ColumnLayout {
            id: contentColumn
            objectName: "blockEditorContentColumn"
            
            readonly property real lineNumberMargin: EditorPreferences.showLineNumbers
                ? Math.max(32, String(root.blockLineNumbers[root.blockLineNumbers.length - 1] || 1).length * ThemeManager.fontSizeSmall * 0.7) + ThemeManager.spacingSmall : 0
            readonly property int sideMargin: formatBar._isMobile
                ? ThemeManager.spacingXXLarge
                : Math.max(ThemeManager.spacingXXLarge, root.pageIconGutterWidth)
            width: root.fullWidth
                ? Math.max(0, parent.width - (root.fullWidthHorizontalGutter + lineNumberMargin) * 2)
                : Math.min(ThemeManager.editorMaxWidth, parent.width - (sideMargin + lineNumberMargin) * 2)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 0

            GridLayout {
                id: pageHeaderLayout
                readonly property bool compact: !formatBar._isMobile
                // Size hints read the width the column offers, not the width this layout assigns itself,
                // so a rearrange cannot change its own inputs.
                readonly property real availableWidth: Math.max(0, contentColumn.width - Layout.leftMargin - Layout.rightMargin)
                columns: compact ? 2 : 1
                columnSpacing: ThemeManager.spacingMedium
                rowSpacing: ThemeManager.spacingSmall
                Layout.fillWidth: true
                Layout.minimumHeight: compact ? pageIconButton.height : 0
                Layout.topMargin: compact ? ThemeManager.spacingSmall : ThemeManager.spacingXLarge
                Layout.bottomMargin: ThemeManager.spacingLarge
                // Full width lets blocks run under the page icon, so indent the header to keep the icon on screen.
                Layout.leftMargin: ThemeManager.spacingSmall + (root.fullWidth
                    ? Math.max(0, root.pageIconGutterWidth - ThemeManager.spacingSmall
                               - root.fullWidthHorizontalGutter - contentColumn.lineNumberMargin)
                    : 0)
                Layout.rightMargin: 0

                BreadcrumbTrail {
                    id: breadcrumbTrail
                    objectName: "blockEditorBreadcrumbTrail"
                    titleHeight: titleInput.height
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    Layout.row: 0
                    Layout.column: pageHeaderLayout.compact ? 1 : 0
                    Layout.maximumWidth: pageHeaderLayout.compact ? Math.max(0, pageHeaderLayout.availableWidth - titleHeader.Layout.minimumWidth - pageHeaderLayout.columnSpacing) : Infinity
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: pageHeaderLayout.compact ? Layout.maximumWidth : -1
                    pageId: root.pageId
                    pageTitle: root.pageTitle
                    availablePages: root.availablePages || []
                    alignment: pageHeaderLayout.compact ? "right" : GeneralPreferences.breadcrumbAlignment

                    onPageSelected: function(targetPageId) {
                        if (!targetPageId || targetPageId === "" || targetPageId === root.pageId) return
                        root.navigateToPage(targetPageId)
                    }
                }

                FontMetrics {
                    id: titleMetrics
                    font: titleInput.font
                }

                Item {
                    id: titleHeader
                    Layout.row: pageHeaderLayout.compact ? 0 : 1
                    Layout.column: 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: pageHeaderLayout.compact ? Math.max(pageIconButton.height, titleInput.height) : titleInput.height
                    Layout.minimumWidth: pageHeaderLayout.compact ? Math.min(pageHeaderLayout.availableWidth * 0.75, Math.max(180, titleMetrics.advanceWidth(titleInput.text))) : 0
                    Layout.columnSpan: breadcrumbTrail.visible ? 1 : pageHeaderLayout.columns

                    Item {
                        id: pageIconButton
                        objectName: "pageIconButton"

                        width: 36
                        height: 40
                        x: -width - ThemeManager.spacingSmall
                        anchors.verticalCenter: titleInput.verticalCenter

                        Rectangle {
                            anchors.fill: parent
                            radius: ThemeManager.radiusLarge
                            color: ThemeManager.surfaceHover
                            opacity: (iconHover.containsMouse || pageIconSelector.opened) && !root.isFilePage ? 1 : 0
                            Behavior on opacity { NumberAnimation { duration: ThemeManager.animationFast } }
                        }

                        Text {
                            anchors.centerIn: parent
                            text: root.pageIcon && root.pageIcon !== "" ? root.pageIcon : "📄"
                            font.pixelSize: 28
                            verticalAlignment: Text.AlignVCenter
                        }

                        MouseArea {
                            id: iconHover
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            enabled: !root.readOnly
                            onClicked: if (!root.isFilePage) pageIconSelector.openNear(pageIconButton)
                        }
                    }

                    // Page title
                    TextEdit {
                        id: titleInput
                        objectName: "titleInput"

                        x: 0
                        width: Math.max(0, parent.width - x)
                        anchors.verticalCenter: parent.verticalCenter
                        verticalAlignment: TextEdit.AlignVCenter
                        horizontalAlignment: TextEdit.AlignLeft
                        height: Math.max(ThemeManager.fontSizeH1 + ThemeManager.spacingSmall, contentHeight)

                    text: Placeholders.editablePageTitle(pageTitle)
                    readOnly: root.readOnly || root.isFilePage
                    selectByMouse: !root.readOnly
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    clip: false
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeH1
                    font.weight: Font.Bold

                    Text {
                        anchors.fill: parent
                        text: Placeholders.pageTitle("")
                        color: ThemeManager.textPlaceholder
                        font: parent.font
                        verticalAlignment: Text.AlignVCenter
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
                            console.log("SYNCUI: BlockEditor titleInput textChanged pageId=", root.pageId,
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
                            console.log("SYNCUI: BlockEditor titleInput focusChanged pageId=", root.pageId,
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
                            scheduleLater(() => root.focusBlockAtDeferred(0, 0))
                            return
                        }
                        if (isPlainArrowNavigationModifier(event.modifiers) && event.key === Qt.Key_Down) {
                            event.accepted = true
                            scheduleLater(() => root.focusBlockAtDeferred(0, 0))
                            return
                        }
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

            // Blocks
    Repeater {
        id: blockRepeater
        model: blockModel
                
                delegate: Block {
            Layout.fillWidth: true
            objectName: "blockDelegate_" + index
                    
            blockIndex: index
            editor: root
            enabled: !root.readOnly
            blockId: model.blockId
            blockType: model.blockType
            content: model.content
            depth: model.depth
            checked: model.checked
                    collapsed: model.collapsed
                    language: model.language
                    headingLevel: model.headingLevel
                    debugKanban: root.debugKanban
                    
                    onContentEdited: function(newContent) {
                        const item = blockRepeater.itemAt(index)
                        const tc = item && item.textControl ? item.textControl : null
                        const curPos = (tc && ("cursorPosition" in tc)) ? tc.cursorPosition : 0
                        const selStart = (tc && ("selectionStart" in tc)) ? tc.selectionStart : -1
                        const selEnd = (tc && ("selectionEnd" in tc)) ? tc.selectionEnd : -1
                        root.recordTypingEdit(index, model.content || "", newContent || "", curPos, selStart, selEnd)

                        model.content = newContent
                        currentBlockIndex = index
                        scheduleAutosave()

                        if (root.convertLeadingTodoMarker(index, newContent, curPos)) {
                            slashMenu.close()
                            root.scheduleEnsureFocusedCursorVisible()
                            return
                        }

                        if (root.expandAtNowShortcut(index, newContent, curPos)) {
                            if (root.pendingSlashBlockIndex === index) {
                                root.pendingSlashBlockIndex = -1
                                root.pendingSlashReplaceStart = -1
                                root.pendingSlashReplaceEnd = -1
                                root.pendingSlashInline = false
                            }
                            slashMenu.close()
                            root.scheduleEnsureFocusedCursorVisible()
                            return
                        }
                        
                        // Slash command: allow invocation mid-block (at a whitespace boundary).
                        const token = root.slashTokenAt(newContent, curPos)
                        const wantsSlash = token !== null && token.end >= token.start + 1
                        if (wantsSlash) {
                            slashMenu.currentBlockIndex = index
                            slashMenu.filterText = token.filter || ""
                            root.pendingSlashBlockIndex = index
                            root.pendingSlashReplaceStart = token.start
                            root.pendingSlashReplaceEnd = token.end
                            const before = (newContent || "").substring(0, token.start)
                            const after = (newContent || "").substring(token.end)
                            root.pendingSlashInline = before.trim().length > 0 || after.trim().length > 0
                            const blockItem = blockRepeater.itemAt(index)
                            if (blockItem) {
                                const p = blockItem.mapToItem(null, ThemeManager.spacingLarge, blockItem.height)
                                slashMenu.desiredX = p.x
                                slashMenu.desiredY = p.y
                            } else {
                                const p = root.mapToItem(null, contentColumn.x + ThemeManager.spacingLarge, contentColumn.y)
                                slashMenu.desiredX = p.x
                                slashMenu.desiredY = p.y
                            }
                            slashMenu.open()
                        } else {
                            if (root.pendingSlashBlockIndex === index) {
                                root.pendingSlashBlockIndex = -1
                                root.pendingSlashReplaceStart = -1
                                root.pendingSlashReplaceEnd = -1
                                root.pendingSlashInline = false
                            }
                            slashMenu.close()
                        }
                        root.scheduleEnsureFocusedCursorVisible()
                    }

                    onLanguageEdited: function(newLanguage) {
                        if (model.language === newLanguage) {
                            return
                        }
                        model.language = newLanguage
                        currentBlockIndex = index
                        scheduleAutosave()
                    }
                    
                    onBlockEnterPressed: {
                        root.handleEnterPressedAt(index)
                    }
                    
                    onBlockBackspaceOnEmpty: {
                        if (index > 0) {
                            // Defer model mutation until after the key event finishes dispatching.
                            // Removing the currently-focused delegate can otherwise cause teardown
                            // while the TextEdit is still processing Backspace.
                            root.focusBlockAt(index - 1, -1)
                            const capturedIndex = index
                            scheduleLater(() => root.deleteBlockAt(capturedIndex, false))
                        }
                    }
                    
                    onRequestIndent: {
                        if (model.depth < 5) {
                            model.depth = model.depth + 1
                        }
                    }
                    
                    onRequestOutdent: {
                        if (model.depth > 0) {
                            model.depth = model.depth - 1
                        }
                    }
                    
                    onRequestMoveUp: {
                        if (index > 0) {
                            blockModel.move(index, index - 1, 1)
                        }
                    }
                    
                    onRequestMoveDown: {
                        if (index < blockModel.count - 1) {
                            blockModel.move(index, index + 1, 1)
                        }
                    }
                    
                    onBlockCheckedToggled: {
                        model.checked = !model.checked
                        scheduleAutosave()
                    }
                    
                    onBlockCollapseToggled: {
                        model.collapsed = !model.collapsed
                    }
                    
                    onBlockFocused: {
                        root.finalizeTypingMacro()
                        if (!root.keyboardSelecting && !root.selectionDragging && !root.blockRangeSelecting && root.selectionAnchorBlockIndex >= 0) {
                            root.clearCrossBlockSelection()
                        }
                        currentBlockIndex = index
                        root.blockFocused(index)
                        root.scheduleEnsureFocusedCursorVisible()
                    }

                    onCursorMoved: function(pos) {
                        root.cursorMoved(index, pos)
                    }
                    
                    onLinkClicked: function(linkedPageId) {
                        root.navigateToPage(linkedPageId)
                    }
                }
            }
            
            // Add block button (appears at end)
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                Layout.topMargin: ThemeManager.spacingMedium
                
                Rectangle {
                    anchors.fill: parent
                    color: addBlockMouse.containsMouse ? ThemeManager.surfaceHover : "transparent"
                    radius: ThemeManager.radiusSmall
                    
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: ThemeManager.spacingMedium
                        
                        Text {
                            text: "+"
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeLarge
                        }
                        
                        Text {
                            text: qsTr("Add a block")
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeNormal
                            visible: addBlockMouse.containsMouse
                        }
                    }
                    
                    MouseArea {
                        id: addBlockMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        
                        onClicked: {
                            let newIdx = blockModel.count
                            blockModel.append({
                                blockId: generateUuid(),
                                blockType: "paragraph",
                                content: "",
                                depth: 0,
                                checked: false,
                                collapsed: false,
                                language: "",
                                headingLevel: 0
                            })
                            // Focus the new block
                            focusTimer.targetIndex = newIdx
                            focusTimer.targetCursorPos = -1
                            focusTimer.attemptsRemaining = 10
                            focusTimer.start()
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: root.keyboardInset > 0 ? (root.keyboardInset + ThemeManager.spacingXLarge) : 0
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

    Item {
        id: mobileRightMarginDismissZone
        objectName: "mobileRightMarginDismissZone"
        parent: root
        x: flickable.x + contentColumn.x + contentColumn.width
        y: flickable.y
        width: Math.max(0, flickable.width - (contentColumn.x + contentColumn.width))
        height: flickable.height
        z: flickable.z + 1
        visible: mobileKeyboardDismissEnabled && width > 0

        // A TapHandler, unlike a MouseArea, lets swipes that start in the margin reach the Flickable and
        // scroll bar below. Dismissing on press, not on tap, also hides the keyboard when they scroll.
        TapHandler {
            onPressedChanged: if (pressed) root.dismissMobileKeyboardPreservingCursor()
        }
    }

    Shortcut {
        enabled: root.visible && root.enabled && root.hasCrossBlockSelection && (WindowManager.windowCount <= 1 || root.Window.active)
        sequences: [StandardKey.Copy]
        context: Qt.ApplicationShortcut
        onActivated: root.copyCrossBlockSelectionToClipboard()
    }

    Shortcut {
        enabled: root.visible && root.enabled && root.hasCrossBlockSelection && (WindowManager.windowCount <= 1 || root.Window.active)
        sequences: [StandardKey.Cut]
        context: Qt.ApplicationShortcut
        onActivated: root.cutCrossBlockSelectionToClipboard()
    }

    Timer {
        id: autoscrollTimer
        interval: 16
        repeat: true
        running: root.selectionDragging || root.blockRangeSelecting || root.reorderDragging
        onTriggered: {
            if (root.selectionDragging) {
                root.updateCrossBlockSelection(root.lastSelectionPoint)
            } else if (root.blockRangeSelecting) {
                root.updateBlockRangeSelectionByEditorY(root.lastSelectionPoint.y)
            } else if (root.reorderDragging) {
                root.updateReorderBlockByEditorY(root.lastReorderPoint.y)
            }
        }
    }

    Menu {
        id: multiBlockContextMenu
        objectName: "multiBlockContextMenu"

        MenuItem {
            text: qsTr("Cut")
            enabled: root.hasCrossBlockSelection
            onTriggered: root.cutCrossBlockSelectionToClipboard()
        }

        MenuItem {
            text: qsTr("Copy")
            enabled: root.hasCrossBlockSelection
            onTriggered: root.copyCrossBlockSelectionToClipboard()
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Delete")
            enabled: root.hasCrossBlockSelection
            onTriggered: root.deleteCrossBlockSelection()
        }
    }

    Menu {
        id: textEditContextMenu
        objectName: "textEditContextMenu"
        palette.window: ThemeManager.surface
        palette.base: ThemeManager.surface
        palette.windowText: ThemeManager.text
        palette.text: ThemeManager.text
        palette.buttonText: ThemeManager.text
        palette.highlight: ThemeManager.surfaceHover
        palette.highlightedText: ThemeManager.text

        SpellCheckMenu {
            id: spellingMenu
            objectName: "blockSpellingMenu"
        }

        readonly property bool hasTarget: root.textEditContextTarget !== null
        readonly property bool hasSelection: root.textControlHasSelection(root.textEditContextTarget)

        MenuItem {
            text: qsTr("Cut")
            palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
            palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
            enabled: textEditContextMenu.hasTarget && textEditContextMenu.hasSelection
            onTriggered: {
                if (root.textEditContextTarget && "cut" in root.textEditContextTarget) {
                    root.textEditContextTarget.cut()
                }
            }
        }

        MenuItem {
            text: qsTr("Copy")
            palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
            palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
            enabled: textEditContextMenu.hasTarget && textEditContextMenu.hasSelection
            onTriggered: {
                if (root.textEditContextTarget && "copy" in root.textEditContextTarget) {
                    root.textEditContextTarget.copy()
                }
            }
        }

        MenuItem {
            text: qsTr("Paste")
            enabled: textEditContextMenu.hasTarget
            onTriggered: {
                root.pasteIntoTextContextTarget()
            }
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Select all")
            enabled: textEditContextMenu.hasTarget
            onTriggered: {
                if (root.textEditContextTarget && "selectAll" in root.textEditContextTarget) {
                    root.textEditContextTarget.selectAll()
                }
            }
        }

        MenuSeparator {
            id: blockExtensionsSeparator
            visible: root.extensionRegistry.available
            height: visible ? implicitHeight : 0
        }

        ExtensionContextItems {
            menu: textEditContextMenu
            marker: blockExtensionsSeparator
            registry: root.extensionRegistry
            hasSelection: !!root.extensionContextTarget && root.extensionContextTarget.text !== ""
            onCommandTriggered: function(packageId, commandId) {
                root.runExtensionCommand(packageId, commandId, root.extensionContextTarget)
            }
        }

        ExtensionsMenu {
            id: blockExtensionsMenu
            registry: root.extensionRegistry
            objectName: "blockExtensionsMenu"
            onCommandTriggered: function(packageId, commandId) {
                root.runExtensionCommand(packageId, commandId, root.extensionContextTarget)
            }
            onManageRequested: root.extensionSettingsRequested()
        }

        onAboutToShow: blockExtensionsMenu.syncEntryVisibility(textEditContextMenu)
    }
    
    // Slash command menu
    SlashMenu {
        id: slashMenu
        objectName: "slashMenu"
        replProviders: root.readOnly ? [] : schemeRepl.providers.filter(p => p.available || p.external)
        
        onCommandSelected: function(command) {
            let idx = slashMenu.currentBlockIndex
            if (idx >= 0 && idx < blockModel.count) {
                const inline = root.pendingSlashInline && root.pendingSlashBlockIndex === idx &&
                               root.pendingSlashReplaceStart >= 0 && root.pendingSlashReplaceEnd >= 0
                const inlineBlockTransform = inline && root.slashCommandTransformsBlock(command)
                const needsImmediateMutation = command.type !== "date" &&
                                              command.type !== "datetime" &&
                                              command.type !== "image" &&
                                              command.type !== "workspaceFile"
                const needsBlockMutation = !inline || inlineBlockTransform
                if (needsImmediateMutation) {
                    if (needsBlockMutation) blockModel.beginUndoMacro("Slash command")
                }

                if (inline && (command.type === "date" || command.type === "datetime")) {
                    root.pendingInlineDateInsert = {
                        blockIndex: idx,
                        start: root.pendingSlashReplaceStart,
                        end: root.pendingSlashReplaceEnd,
                        includeTime: command.type === "datetime"
                    }
                    datePicker.selectedDate = new Date()
                    datePicker.includeTime = command.type === "datetime"
                    datePicker.open()
                } else if (inline && command.type === "now") {
                    root.replaceBlockContentRange(idx, root.pendingSlashReplaceStart, root.pendingSlashReplaceEnd, formatLocalDateTime(new Date()))
                } else if (inlineBlockTransform) {
                    const nextContent = root.contentWithoutSlashToken(idx, root.pendingSlashReplaceStart, root.pendingSlashReplaceEnd)
                    root.transformBlockFromSlashCommand(idx, command, nextContent)
                } else if (command.type === "page") {
                    const query = ""
                    const item = blockRepeater.itemAt(idx)
                    const tc = item && item.textControl ? item.textControl : null
                    inlinePagePicker._blockIndex = idx
                    inlinePagePicker._replaceStart = root.pendingSlashReplaceStart
                    inlinePagePicker._replaceEnd = root.pendingSlashReplaceEnd
                    if (tc && ("cursorRectangle" in tc)) {
                        const rect = tc.cursorRectangle
                        const p = tc.mapToItem(root, rect.x, rect.y + rect.height)
                        inlinePagePicker.openAt(p.x, p.y + ThemeManager.spacingSmall, query)
                    } else {
                        inlinePagePicker.openAt(ThemeManager.spacingLarge, ThemeManager.spacingLarge, query)
                    }
                } else if (command.type === "pageTemplate") {
                    const item = blockRepeater.itemAt(idx)
                    const tc = item && item.textControl ? item.textControl : null
                    inlineTemplatePicker._blockIndex = idx
                    inlineTemplatePicker._replaceStart = root.pendingSlashReplaceStart
                    inlineTemplatePicker._replaceEnd = root.pendingSlashReplaceEnd
                    inlineTemplatePicker.availablePages = typeof root.templatePagesProvider === "function"
                        ? (root.templatePagesProvider() || []) : []
                    if (tc && ("cursorRectangle" in tc)) {
                        const rect = tc.cursorRectangle
                        const p = tc.mapToItem(root, rect.x, rect.y + rect.height)
                        inlineTemplatePicker.openAt(p.x, p.y + ThemeManager.spacingSmall, "")
                    } else {
                        inlineTemplatePicker.openAt(ThemeManager.spacingLarge, ThemeManager.spacingLarge, "")
                    }
                } else if (command.type === "workspaceFile") {
                    root.requestWorkspaceFileLink(command, idx, root.pendingSlashReplaceStart, root.pendingSlashReplaceEnd)
                } else if (!inline && command.type === "date") {
                    pendingDateInsertBlockIndex = idx
                    datePicker.selectedDate = new Date()
                    datePicker.includeTime = false
                    datePicker.open()
                } else if (!inline && command.type === "datetime") {
                    pendingDateInsertBlockIndex = idx
                    datePicker.selectedDate = new Date()
                    datePicker.includeTime = true
                    datePicker.open()
                } else if (!inline && command.type === "now") {
                    blockModel.setProperty(idx, "blockType", "paragraph")
                    blockModel.setProperty(idx, "content", formatLocalDateTime(new Date()))
                    scheduleAutosave()
                    scheduleLater(() => root.focusBlock(idx))
                } else if (command.type === "image") {
                    if (!inline) startImageUpload(idx)
                } else if (command.type === "columns") {
                    const count = command.count || 2
                    let cols = []
                    for (let i = 0; i < count; i++) cols.push("")
                    if (!inline) {
                        blockModel.setProperty(idx, "blockType", "columns")
                        blockModel.setProperty(idx, "content", JSON.stringify({ cols: cols }))
                    }
                } else if (command.type === "table") {
                    if (!inline) {
                        blockModel.setProperty(idx, "blockType", "table")
                        blockModel.setProperty(idx,
                                               "content",
                                               root.defaultTableContent(command.rows || 3,
                                                                        command.columns || 3))
                    }
                } else if (command.type === "kanban") {
                    if (!inline) {
                        blockModel.setProperty(idx, "blockType", "kanban")
                        blockModel.setProperty(idx, "content", defaultKanbanContent())
                    }
                } else if (command.type === "recurring") {
                    if (!inline) {
                        blockModel.setProperty(idx, "blockType", "recurring")
                        blockModel.setProperty(idx, "content", defaultRecurringListContent())
                    }
                } else if (command.type === "calendar") {
                    if (!inline) {
                        blockModel.setProperty(idx, "blockType", "calendar")
                        blockModel.setProperty(idx, "content", defaultCalendarContent(command.view))
                    }
                } else if (command.type === "chat") {
                    if (!inline) {
                        blockModel.setProperty(idx, "blockType", "chat")
                        blockModel.setProperty(idx, "content", defaultChatContent())
                    }
                } else {
                    // Transform current block
                    if (!inline) {
                        root.transformBlockFromSlashCommand(idx, command, "")
                    }
                }
                if (needsImmediateMutation) {
                    if (needsBlockMutation) blockModel.endUndoMacro()
                }
                if (!inline || inlineBlockTransform) scheduleAutosave()
                const shouldRefocus = command.type !== "date" &&
                                      command.type !== "datetime" &&
                                      command.type !== "image" &&
                                      command.type !== "page" &&
                                      command.type !== "pageTemplate" &&
                                      command.type !== "workspaceFile"
                if (shouldRefocus && (!inline || inlineBlockTransform)) {
                    scheduleLater(() => {
                        const item = blockRepeater.itemAt(idx)
                        if ((command.type === "columns" || command.type === "table" || command.type === "recurring") &&
                            item && item.blockControl && ("focusEntry" in item.blockControl)) {
                            item.blockControl.focusEntry(false)
                        } else {
                            root.focusBlock(idx)
                        }
                    })
                }
            }
        }
    }

    InlinePagePickerPopup {
        id: inlinePagePicker
        parent: root
        z: 20000
        availablePages: root.availablePages || []
        parentPageId: root.pageId || ""

        property int _blockIndex: -1
        property int _replaceStart: -1
        property int _replaceEnd: -1

        onPageSelected: function(pageId, pageTitle) {
            if (_blockIndex < 0) return
            root.insertPageLinkAt(_blockIndex, _replaceStart, _replaceEnd, pageId, pageTitle)
            _blockIndex = -1
            _replaceStart = -1
            _replaceEnd = -1
        }

        onCreatePageRequested: function(title) {
            if (_blockIndex < 0) return
            root.createChildPageInlineRequested(title, _blockIndex, _replaceStart, _replaceEnd)
            _blockIndex = -1
            _replaceStart = -1
            _replaceEnd = -1
        }
    }

    PageLoadingIndicator {
        id: pageSyncLoadingIndicator
        objectName: "pageSyncLoadingIndicator"
        active: root.showContentLoading
        text: qsTr("Checking your other devices…")
        anchors.horizontalCenter: flickable.horizontalCenter
        anchors.verticalCenter: flickable.verticalCenter
        anchors.verticalCenterOffset: -flickable.height * 0.1
        z: 10
    }

    InlinePagePickerPopup {
        id: inlineTemplatePicker
        objectName: "inlineTemplatePicker"
        parent: root
        z: 20000
        allowCreate: false
        placeholderText: qsTr("Template…")
        parentPageId: root.pageId || ""

        property int _blockIndex: -1
        property int _replaceStart: -1
        property int _replaceEnd: -1

        onPageSelected: function(pageId, pageTitle) {
            if (_blockIndex < 0) return
            root.createChildPageFromTemplateInlineRequested(pageId, _blockIndex, _replaceStart, _replaceEnd)
            _blockIndex = -1
            _replaceStart = -1
            _replaceEnd = -1
        }
    }

    DatePickerPopup {
        id: datePicker
        onAccepted: function(date) {
            if (root.pendingInlineDateInsert) {
                const payload = root.pendingInlineDateInsert
                root.pendingInlineDateInsert = null
                root.replaceBlockContentRange(
                    payload.blockIndex,
                    payload.start,
                    payload.end,
                    (payload.includeTime ? formatLocalDateTime(date) : formatLocalDate(date)))
                return
            }

            const idx = pendingDateInsertBlockIndex
            pendingDateInsertBlockIndex = -1
            if (idx < 0 || idx >= blockModel.count) return
            blockModel.setProperty(idx, "blockType", "paragraph")
            blockModel.setProperty(idx, "content", datePicker.includeTime ? formatLocalDateTime(date) : formatLocalDate(date))
            scheduleAutosave()
            scheduleLater(() => root.focusBlock(idx))
        }
        onCanceled: pendingDateInsertBlockIndex = -1
    }

    PageIconSelectorPopup {
        id: pageIconSelector
        parent: root
        currentIcon: root.pageIcon && root.pageIcon !== "" ? root.pageIcon : "📄"
        onIconSelected: function(icon) {
            root.pageIconSelected(root.pageId, icon)
        }
    }

    function ensureImageFileDialog() {
        if (!imageFileDialog) {
            imageFileDialog = Qt.createQmlObject(
                "import QtQuick\n" +
                "import QtQuick.Dialogs\n" +
                "FileDialog {}",
                root,
                "imageFileDialog")
            imageFileDialog.title = qsTr("Select an image")
            imageFileDialog.nameFilters = [qsTr("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"), qsTr("All files (*)")]

            imageFileDialog.accepted.connect(function() {
                const dataUrl = Clipboard.importImageFile(imageFileDialog.selectedFile)
                if (!dataUrl || dataUrl.length === 0) {
                    console.log("BlockEditor: Failed to import image:", imageFileDialog.selectedFile)
                    pendingImageUploadBlockIndex = -1
                    return
                }
                const attachmentId = DataStore.saveAttachmentFromDataUrl(dataUrl)
                if (!attachmentId || attachmentId.length === 0) {
                    console.log("BlockEditor: Failed to store image attachment:", imageFileDialog.selectedFile)
                    pendingImageUploadBlockIndex = -1
                    return
                }

                const idx = pendingImageUploadBlockIndex
                pendingImageUploadBlockIndex = -1
                if (idx < 0 || idx >= blockModel.count) return

                blockModel.setProperty(idx, "blockType", "image")
                blockModel.setProperty(idx, "content", JSON.stringify({ src: "image://attachments/" + attachmentId, w: 0, h: 0 }))
                scheduleAutosave()
            })

            imageFileDialog.rejected.connect(function() {
                pendingImageUploadBlockIndex = -1
            })
        }
        return imageFileDialog
    }

    function openImageFileDialog() {
        ensureImageFileDialog().open()
    }

    property var imageFileDialog: null
    
    function convertTodoToParagraphAt(blockIndex, cursorPos) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return false
        const row = blockModel.get(blockIndex)
        if (!row || row.blockType !== "todo") return false
        blockModel.setProperty(blockIndex, "blockType", "paragraph")
        blockModel.setProperty(blockIndex, "checked", false)
        scheduleAutosave()
        const focusPos = Math.max(0, cursorPos || 0)
        scheduleLater(() => root.focusBlockAt(blockIndex, focusPos))
        return true
    }

    property int pendingLinkBlockIndex: -1
    
    // Called when user selects a page from page picker
    function setLinkTarget(pageId, pageTitle) {
        if (pendingLinkBlockIndex >= 0 && pendingLinkBlockIndex < blockModel.count) {
            root.setLinkAtIndex(pendingLinkBlockIndex, pageId, pageTitle)
        }
        pendingLinkBlockIndex = -1
    }

    function setLinkAtIndex(blockIndex, pageId, pageTitle) {
        if (blockIndex < 0 || blockIndex >= blockModel.count) return
        blockModel.setProperty(blockIndex, "blockType", "paragraph")
        const href = "zinc://page/" + (pageId || "")
        blockModel.setProperty(blockIndex,
                               "content",
                               InlineRichText.serialize(pageTitle || Placeholders.untitledPage,
                                                        [{
                                                            start: 0,
                                                            end: (pageTitle || Placeholders.untitledPage).length,
                                                            attrs: { href: href }
                                                        }]))
        scheduleAutosave()
    }
    
    property int currentBlockIndex: -1
    
    // Timer to focus blocks after they're created
    Timer {
        id: focusTimer
        property int targetIndex: -1
        property int targetCursorPos: -1
        property int attemptsRemaining: 0
        interval: 50
        onTriggered: {
            if (targetIndex >= 0 && targetIndex < blockRepeater.count) {
                const item = blockRepeater.itemAt(targetIndex)
                if (item) {
                    root.focusBlockAt(targetIndex, targetCursorPos)
                    attemptsRemaining = 0
                } else if (attemptsRemaining > 0) {
                    attemptsRemaining = attemptsRemaining - 1
                    focusTimer.start()
                    return // Keep the requested cursor position until the block exists.
                }
            } else if (attemptsRemaining > 0) {
                attemptsRemaining = attemptsRemaining - 1
                focusTimer.start()
                return
            }
            targetCursorPos = -1
        }
    }
    
    // Focus a specific block by index
    function focusBlockAt(idx, cursorPos) {
        if (idx < 0 || idx >= blockRepeater.count) return
        const item = blockRepeater.itemAt(idx)
        if (!item) return
        logLoadTrace("focusBlockAt", { index: idx, cursorPos: cursorPos })
        if (item.blockControl && ("focusEntry" in item.blockControl)) {
            item.blockControl.focusEntry(cursorPos < 0)
            return
        }
        const target = ensureBlockTextControl(item) || item
        target.forceActiveFocus()
        if ("cursorPosition" in target) {
            const text = target.text || ""
            const pos = (cursorPos === undefined || cursorPos < 0) ? text.length : Math.min(cursorPos, text.length)
            target.cursorPosition = pos
        }
    }

    function blockItemAt(idx) {
        if (idx < 0 || idx >= blockRepeater.count) return null
        return blockRepeater.itemAt(idx)
    }

    // Text blocks build their editable control on first use; item.textControl stays null until
    // then. Call this where the editor acts on a block (focus, selection ends, caret mapping);
    // plain reads such as "is this block focused?" can treat null as "not editing".
    function ensureBlockTextControl(item) {
        if (!item) return null
        return ("ensureTextControl" in item) ? item.ensureTextControl() : (item.textControl || null)
    }

    function focusTodoCheckboxAt(idx) {
        const item = blockItemAt(idx)
        const checkbox = item && item.todoCheckboxControl ? item.todoCheckboxControl : null
        if (!checkbox) return false
        checkbox.forceActiveFocus()
        return true
    }

    function navigateFromTodoCheckbox(blockIndex, key) {
        const direction = key === Qt.Key_Up ? -1 : (key === Qt.Key_Down ? 1 : 0)
        if (direction === 0) return false

        const targetIndex = blockIndex + direction
        if (targetIndex < 0 || targetIndex >= blockModel.count) return false

        const target = blockModel.get(targetIndex)
        if (target && target.blockType === "todo") {
            return focusTodoCheckboxAt(targetIndex)
        }

        focusBlockAt(targetIndex, direction < 0 ? -1 : 0)
        return true
    }

    function adjacentBlockNavigation(blockIndex, key, cursorPos, textLen) {
        const count = blockModel.count
        const idx = blockIndex
        const pos = cursorPos === undefined ? -1 : cursorPos
        if (idx < 0 || idx >= count) return { handled: false, targetIndex: -1, targetPos: 0 }

        const item = blockRepeater.itemAt(idx)
        const tc = ensureBlockTextControl(item)
        if (!tc || !("positionToRectangle" in tc) || !("mapToItem" in tc)) {
            return { handled: false, targetIndex: -1, targetPos: 0 }
        }

        const rect = tc.positionToRectangle(Math.max(0, pos))
        const center = tc.mapToItem(root, rect.x, rect.y + rect.height * 0.5)
        const editorX = center.x

        const contentH = ("contentHeight" in tc) ? tc.contentHeight : tc.height
        const topPadding = ("topPadding" in tc) ? tc.topPadding : 0
        const bottomPadding = ("bottomPadding" in tc) ? tc.bottomPadding : 0
        const contentBottom = topPadding > 0 || bottomPadding > 0 ? topPadding + contentH : contentH
        const atTopLine = rect.y <= (topPadding + 0.5)
        const atBottomLine = (rect.y + rect.height) >= (contentBottom - 0.5)

        if (key === Qt.Key_Up && idx === 0 && atTopLine) {
            return { handled: true, targetIndex: -1, targetPos: -1, targetTitle: true }
        }
        if (key === Qt.Key_Up && idx > 0 && atTopLine) {
            const targetIndex = idx - 1
            const targetItem = blockRepeater.itemAt(targetIndex)
            if (targetItem && targetItem.blockType === "kanban") {
                return { handled: true, targetIndex: targetIndex, targetPos: -1 }
            }
            const ttc = ensureBlockTextControl(targetItem)
            if (!ttc || !("positionAt" in ttc) || !("mapFromItem" in ttc)) {
                return { handled: true, targetIndex: targetIndex, targetPos: -1 }
            }
            const ty = ("contentHeight" in ttc) ? Math.max(0, ttc.contentHeight - 1) : Math.max(0, ttc.height - 1)
            const local = ttc.mapFromItem(root, editorX, targetItem.mapToItem(root, 0, 0).y + ty)
            const targetPos = ttc.positionAt(local.x, local.y)
            return { handled: true, targetIndex: targetIndex, targetPos: targetPos }
        }
        if (key === Qt.Key_Down && idx < (count - 1) && atBottomLine) {
            const targetIndex = idx + 1
            const targetItem = blockRepeater.itemAt(targetIndex)
            if (targetItem && targetItem.blockType === "kanban") {
                return { handled: true, targetIndex: targetIndex, targetPos: 0 }
            }
            const ttc = ensureBlockTextControl(targetItem)
            if (!ttc || !("positionAt" in ttc) || !("mapFromItem" in ttc)) {
                return { handled: true, targetIndex: targetIndex, targetPos: 0 }
            }
            const firstRect = ttc.positionToRectangle(0)
            const firstCenterY = firstRect.y + firstRect.height * 0.5
            const rootY = ttc.mapToItem(root, 0, firstCenterY).y
            const local = ttc.mapFromItem(root, editorX, rootY)
            const targetPos = ttc.positionAt(local.x, firstCenterY)
            return { handled: true, targetIndex: targetIndex, targetPos: targetPos }
        }

        return { handled: false, targetIndex: -1, targetPos: 0 }
    }

    function focusBlockAtStart(idx) {
        focusBlockAt(idx, 0)
    }

    function focusBlockAtEnd(idx) {
        focusBlockAt(idx, -1)
    }

    function focusTitleAtEnd() {
        focusTimer.stop()
        titleInput.forceActiveFocus()
        titleInput.cursorPosition = titleInput.text.length
    }

    function activeCursorTargetState() {
        if (titleInput.activeFocus && ("cursorPosition" in titleInput)) {
            return { target: titleInput, cursorPosition: titleInput.cursorPosition }
        }

        for (let i = 0; i < blockRepeater.count; i++) {
            const item = blockRepeater.itemAt(i)
            const tc = item && item.textControl ? item.textControl : null
            if (tc && tc.activeFocus && ("cursorPosition" in tc)) {
                return { target: tc, cursorPosition: tc.cursorPosition }
            }
        }

        return { target: null, cursorPosition: -1 }
    }

    function dismissMobileKeyboardPreservingCursor() {
        if (!mobileKeyboardDismissEnabled) return

        const state = activeCursorTargetState()
        if (state.target && ("focus" in state.target)) {
            state.target.focus = false
        }
        root.forceActiveFocus()
        if (state.target && state.cursorPosition >= 0) {
            state.target.cursorPosition = state.cursorPosition
        }
        Qt.inputMethod.hide()
    }

    function focusBlock(idx) {
        focusBlockAtEnd(idx)
    }

    function focusBlockAtDeferred(idx, cursorPos) {
        focusTimer.targetIndex = idx
        focusTimer.targetCursorPos = cursorPos === undefined ? -1 : cursorPos
        focusTimer.attemptsRemaining = 20
        focusTimer.start()
    }

    function focusContent(contentOnly) {
        if (blockModel.count <= 0) return
        if (hasCrossBlockSelection) {
            const focusControl = ensureBlockTextControl(blockItemAt(selectionFocusBlockIndex))
            if (focusControl) {
                const wasKeyboardSelecting = keyboardSelecting
                keyboardSelecting = true
                focusControl.forceActiveFocus()
                applyCrossBlockSelection()
                keyboardSelecting = wasKeyboardSelecting
                return
            }
        }
        const state = cursorStates[loadedCursorKey]
        const item = state && state.index >= 0 ? blockItemAt(state.index) : null
        const target = state && state.index < 0 && !contentOnly ? titleInput
                     : item ? ensureBlockTextControl(item) : null
        if (target && target.selectionStart !== target.selectionEnd) {
            target.forceActiveFocus()
            return
        }
        if (!contentOnly && state && state.index < 0) {
            titleInput.forceActiveFocus()
            titleInput.cursorPosition = Math.min(state.pos, titleInput.text.length)
            return
        }
        focusBlockAtDeferred(state && state.index >= 0 ? Math.min(state.index, blockModel.count - 1) : 0,
                             state && state.index >= 0 ? state.pos : -1)
    }
}
