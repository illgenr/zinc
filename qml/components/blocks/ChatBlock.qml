import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "ImeGuard.js" as ImeGuard
import "ToggleContent.js" as ToggleContent
import "../../llm/ChatReasoning.js" as Reasoning

Item {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1
    property string prompt: ""
    property string response: ""
    property string responseBlockId: ""
    // The toggle block above the reply that holds the model's reasoning; empty when none.
    property string reasoningBlockId: ""
    // Raw text of the reply being received: reasoning sent in its own field, and the answer
    // text, which may still contain inline <think> tags (see ChatReasoning.splitThinking).
    property string _serverReasoning: ""
    property string _rawAnswer: ""
    property string status: ""
    property string requestId: ""
    // The saved LLM API this block sends to; empty or removed means the default.
    property string routeId: ""
    readonly property var activeRoute: LlmPreferences.routeFor(routeId)
    readonly property bool routePickerAvailable: LlmPreferences.routes.length > 1
    property alias textControl: promptText
    // Saved when the server ends the reply with finish_reason "length".
    readonly property string tokenLimitStatus: "Stopped at the token limit." // i18n-ignore: saved status, translated in displayStatus

    signal contentEdited(string newContent)
    signal blockFocused()
    signal backspaceOnEmpty()

    readonly property bool controlsActive: promptText.activeFocus || sendButton.activeFocus || sendButton.hovered
                                           || routeSelector.activeFocus || routeSelector.hovered
                                           || routeSelector.popup.visible
    readonly property bool promptChromeVisible: controlsActive || promptText.text.length > 0
    readonly property bool narrowLayout: width < 420 || PlatformInfo.os === "android" || PlatformInfo.os === "ios"

    function parseContent() {
        if ((content || "").trim() === "") {
            prompt = ""
            response = ""
            status = ""
            routeId = ""
            return
        }
        try {
            const obj = JSON.parse(content)
            prompt = obj.prompt || ""
            response = obj.response || ""
            responseBlockId = obj.responseBlockId || ""
            reasoningBlockId = obj.reasoningBlockId || ""
            status = obj.status || ""
            routeId = obj.routeId || ""
        } catch (e) {
            prompt = content
            response = ""
            responseBlockId = ""
            reasoningBlockId = ""
            status = ""
            routeId = ""
        }
    }

    function serialized(nextStatus) {
        const data = {
            prompt: promptText.text,
            responseBlockId: responseBlockId,
            status: nextStatus === undefined ? status : nextStatus
        }
        if (routeId !== "") data.routeId = routeId
        if (reasoningBlockId !== "") data.reasoningBlockId = reasoningBlockId
        return JSON.stringify(data)
    }

    function selectRoute(index) {
        const route = LlmPreferences.routes[index]
        if (!route || route.id === routeId) return
        routeId = route.id
        save()
    }

    // status is saved in the block, so the two progress values stay English and are translated here.
    function displayStatus(value) {
        if (value === "Sending...") return qsTr("Sending...")
        if (value === "Streaming...") return qsTr("Streaming...")
        if (value === root.tokenLimitStatus) return qsTr("Stopped at the token limit. Raise Max tokens for this API in Settings.")
        // LlmController failures are saved in English; untranslated text comes back unchanged.
        return qsTranslate("LlmController", value)
    }

    function save(nextStatus) {
        status = nextStatus === undefined ? status : nextStatus
        root.contentEdited(serialized(status))
    }

    function sendPrompt() {
        const text = promptText.text.trim()
        if (text.length === 0) return
        if (status === "Sending..." || status === "Streaming...") return

        prompt = promptText.text
        prepareResponseBlocks()
        save("Sending...")

        const context = editor && editor.currentPageMarkdown ? editor.currentPageMarkdown() : ""
        const route = activeRoute
        requestId = llm.sendChat(route ? route.apiUrl : "", route ? route.model : "", context, prompt,
                                 LlmPreferences.routeMaxTokens(route))
    }

    // Empties the reply block (creating it if needed) before a new request.
    function prepareResponseBlocks() {
        response = ""
        _serverReasoning = ""
        _rawAnswer = ""
        if (editor && editor.chatOutputBlockId) {
            responseBlockId = editor.chatOutputBlockId(blockIndex, responseBlockId)
            editor.updateChatOutputBlock(responseBlockId, "")
        }
    }

    function currentReply() {
        const inline = Reasoning.splitThinking(_rawAnswer)
        const reasoning = [_serverReasoning.trim(), inline.reasoning].filter(function(part) { return part !== "" }).join("\n\n")
        return { reasoning: reasoning, answer: inline.answer }
    }

    function flushReply(streaming) {
        const reply = currentReply()
        response = reply.answer
        if (reply.reasoning !== "" && editor && editor.chatReasoningBlockId) {
            reasoningBlockId = editor.chatReasoningBlockId(blockIndex, responseBlockId, reasoningBlockId,
                                                           LlmPreferences.thinkingTrace !== "expanded")
            //: Summary of the toggle block holding a chat reply's reasoning, while it streams
            const label = streaming ? qsTr("Thinking…") : qsTr("Thinking")
            editor.updateChatReasoningBlock(reasoningBlockId, ToggleContent.compose(label, reply.reasoning))
        }
        flushResponseToBlock()
    }

    // Drops the reasoning toggle when the reply had none or traces are not saved.
    function settleReasoning() {
        flushReply(false)
        if (reasoningBlockId === "") return
        if (currentReply().reasoning === "" || LlmPreferences.thinkingTrace === "discard") {
            if (editor && editor.removeChatOutputBlock) editor.removeChatOutputBlock(reasoningBlockId)
            reasoningBlockId = ""
        }
    }

    function receiveReasoning(text) {
        _serverReasoning += text
        status = "Streaming..."
        flushReply(true)
    }

    function receiveAnswer(text) {
        _rawAnswer += text
        status = "Streaming..."
        flushReply(true)
    }

    function completeRequest(finishReason) {
        settleReasoning()
        finishResponseBlock()
        save(finishReason === "length" ? tokenLimitStatus : "")
        if (LlmPreferences.autoCreateInputAfterCompletion && editor && editor.createChatInputBlockAfter) {
            editor.createChatInputBlockAfter(responseBlockId)
        }
    }

    function failRequest(error) {
        settleReasoning()
        finishResponseBlock()
        save(error)
    }

    function flushResponseToBlock() {
        if (editor && editor.updateChatOutputBlock && responseBlockId !== "") {
            editor.updateChatOutputBlock(responseBlockId, response)
        }
    }

    function finishResponseBlock() {
        if (editor && editor.finishChatOutputBlock && responseBlockId !== "") {
            editor.finishChatOutputBlock(responseBlockId, response)
        }
    }

    implicitHeight: card.implicitHeight

    onContentChanged: parseContent()
    Component.onCompleted: parseContent()

    LlmController {
        id: llm

        onChunkReceived: function(id, text) {
            if (id === root.requestId) root.receiveAnswer(text)
        }

        onReasoningReceived: function(id, text) {
            if (id === root.requestId) root.receiveReasoning(text)
        }

        onRequestFinished: function(id, finishReason) {
            if (id === root.requestId) root.completeRequest(finishReason)
        }

        onRequestFailed: function(id, error) {
            if (id === root.requestId) root.failRequest(error)
        }
    }

    Rectangle {
        id: card
        width: parent.width
        implicitHeight: layout.implicitHeight + ThemeManager.spacingMedium * 2
        radius: ThemeManager.radiusMedium
        color: root.promptChromeVisible ? ThemeManager.surface : "transparent"
        border.width: root.promptChromeVisible ? 1 : 0
        border.color: root.promptChromeVisible ? ThemeManager.border : "transparent"

        ColumnLayout {
            id: layout
            anchors.fill: parent
            anchors.margins: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingSmall

            SettingsComboBox {
                id: routeSelector
                objectName: "chatRouteSelector"
                visible: root.routePickerAvailable && root.promptChromeVisible
                Layout.maximumWidth: layout.width
                Layout.preferredWidth: Math.min(layout.width, Math.max(160, implicitWidth))
                Accessible.name: qsTr("LLM API")
                model: LlmPreferences.routes.map(function(route) { return LlmPreferences.routeLabel(route) })
                // ComboBox resets currentIndex when the model is replaced, so it is set here, not bound.
                readonly property int routeIndex: LlmPreferences.routeIndex(root.activeRoute ? root.activeRoute.id : "")
                function syncIndex() { if (currentIndex !== routeIndex) currentIndex = routeIndex }
                onRouteIndexChanged: syncIndex()
                onModelChanged: syncIndex()
                Component.onCompleted: syncIndex()
                onActivated: function(index) { root.selectRoute(index) }
            }

            Flow {
                id: promptRow
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                TextArea {
                    id: promptText
                    objectName: "chatPromptInput"
                    width: sendButton.visible && !root.narrowLayout && promptRow.width >= 360
                        ? Math.max(180, promptRow.width - sendButton.implicitWidth - promptRow.spacing)
                        : promptRow.width
                    implicitHeight: Math.max(44, contentHeight + topPadding + bottomPadding)
                    text: root.prompt
                    placeholderText: qsTr("Ask about this page...")
                    wrapMode: TextEdit.Wrap
                    color: ThemeManager.text
                    placeholderTextColor: ThemeManager.textMuted
                    selectByMouse: true
                    leftPadding: ThemeManager.spacingSmall
                    rightPadding: ThemeManager.spacingSmall
                    topPadding: ThemeManager.spacingSmall
                    bottomPadding: ThemeManager.spacingSmall
                    onActiveFocusChanged: if (activeFocus) root.blockFocused()
                    onTextChanged: if (text !== root.prompt) {
                        root.prompt = text
                        root.save(root.status)
                    }

                    Keys.onPressed: function(event) {
                        if (ImeGuard.ownsKey(inputMethodComposing, event.key)) {
                            event.accepted = true
                            return
                        }
                        if ((event.modifiers & Qt.ControlModifier || event.modifiers & Qt.MetaModifier)
                                && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                            event.accepted = true
                            root.sendPrompt()
                            return
                        }
                        if (event.key === Qt.Key_Backspace && promptText.text.length === 0) {
                            event.accepted = true
                            root.backspaceOnEmpty()
                            return
                        }
                        if ((event.key === Qt.Key_Up || event.key === Qt.Key_Down) &&
                                root.editor && root.editor.handleEditorKeyEvent &&
                                root.editor.handleEditorKeyEvent(event)) {
                            return
                        }
                    }

                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: root.promptChromeVisible ? ThemeManager.surfaceHover : "transparent"
                        border.width: root.promptChromeVisible ? 1 : 0
                        border.color: promptText.activeFocus ? ThemeManager.accent
                                      : root.promptChromeVisible ? ThemeManager.border
                                      : "transparent"
                    }
                }

                Button {
                    id: sendButton
                    text: qsTr("Send")
                    visible: root.controlsActive
                    width: root.narrowLayout ? promptRow.width : implicitWidth
                    enabled: promptText.text.trim().length > 0 && root.status !== "Sending..." && root.status !== "Streaming..."
                    onClicked: root.sendPrompt()

                    contentItem: Text {
                        text: parent.text
                        color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.enabled ? ThemeManager.surfaceHover : ThemeManager.surface
                        border.width: 1
                        border.color: ThemeManager.border
                    }
                }
            }

            TextArea {
                objectName: "chatStatusText"
                Layout.fillWidth: true
                visible: root.status !== ""
                text: root.displayStatus(root.status)
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText

                background: Rectangle {
                    radius: ThemeManager.radiusSmall
                    color: ThemeManager.surfaceHover
                    border.width: 1
                    border.color: ThemeManager.border
                }
            }
        }
    }
}
