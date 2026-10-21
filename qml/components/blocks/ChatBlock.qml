import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "ImeGuard.js" as ImeGuard

Item {
    id: root

    property string content: ""
    property var editor: null
    property int blockIndex: -1
    property string prompt: ""
    property string response: ""
    property string responseBlockId: ""
    property string status: ""
    property string requestId: ""
    property alias textControl: promptText

    signal contentEdited(string newContent)
    signal blockFocused()
    signal backspaceOnEmpty()

    readonly property bool controlsActive: promptText.activeFocus || sendButton.activeFocus || sendButton.hovered
    readonly property bool promptChromeVisible: controlsActive || promptText.text.length > 0
    readonly property bool narrowLayout: width < 420 || Qt.platform.os === "android" || Qt.platform.os === "ios"

    function parseContent() {
        if ((content || "").trim() === "") {
            prompt = ""
            response = ""
            status = ""
            return
        }
        try {
            const obj = JSON.parse(content)
            prompt = obj.prompt || ""
            response = obj.response || ""
            responseBlockId = obj.responseBlockId || ""
            status = obj.status || ""
        } catch (e) {
            prompt = content
            response = ""
            responseBlockId = ""
            status = ""
        }
    }

    function serialized(nextStatus) {
        return JSON.stringify({
            prompt: promptText.text,
            responseBlockId: responseBlockId,
            status: nextStatus === undefined ? status : nextStatus
        })
    }

    // status is saved in the block, so the two progress values stay English and are translated here.
    function displayStatus(value) {
        if (value === "Sending...") return qsTr("Sending...")
        if (value === "Streaming...") return qsTr("Streaming...")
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
        response = ""
        if (editor && editor.chatOutputBlockId) {
            responseBlockId = editor.chatOutputBlockId(blockIndex, responseBlockId)
            editor.updateChatOutputBlock(responseBlockId, "")
        }
        save("Sending...")

        const context = editor && editor.currentPageMarkdown ? editor.currentPageMarkdown() : ""
        requestId = llm.sendChat(LlmPreferences.apiUrl, LlmPreferences.model, context, prompt)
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
            if (id !== root.requestId) return
            root.response += text
            root.status = "Streaming..."
            root.flushResponseToBlock()
        }

        onRequestFinished: function(id) {
            if (id !== root.requestId) return
            root.finishResponseBlock()
            root.save("")
            if (LlmPreferences.autoCreateInputAfterCompletion && editor && editor.createChatInputBlockAfter) {
                editor.createChatInputBlockAfter(responseBlockId)
            }
        }

        onRequestFailed: function(id, error) {
            if (id !== root.requestId) return
            root.finishResponseBlock()
            root.save(error)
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
