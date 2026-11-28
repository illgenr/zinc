import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Popup {
    id: root
    
    property var targetBlock: null
    property int currentBlockIndex: -1
    property real desiredX: 0
    property real desiredY: 0
    readonly property bool _isMobile: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
    
    signal commandSelected(var command)
    
    function show(block, filter) {
        targetBlock = block
        filterText = filter || ""
        updateFilteredCommands()
        open()
    }
    
    function hide() {
        close()
    }
    
    property string filterText: ""
    signal linkPageRequested()
    
    // Labels and descriptions are English data, translated where they are shown (decision 20: other
    // command lists, such as ColumnsBlock's, mark theirs in this context too). `keywords` are extra
    // space-separated search terms; their translation adds terms rather than replacing them, so
    // English names, types and keywords match in every language (decision 5).
    property var commands: [
        { type: "paragraph", label: QT_TR_NOOP("Text"), description: QT_TR_NOOP("Plain text paragraph"), icon: "📝",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "paragraph plain") },
        { type: "heading", level: 1, label: QT_TR_NOOP("Heading 1"), description: QT_TR_NOOP("Large heading"), icon: "H1",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "h1") },
        { type: "heading", level: 2, label: QT_TR_NOOP("Heading 2"), description: QT_TR_NOOP("Medium heading"), icon: "H2",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "h2") },
        { type: "heading", level: 3, label: QT_TR_NOOP("Heading 3"), description: QT_TR_NOOP("Small heading"), icon: "H3",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "h3") },
        { type: "bulleted", label: QT_TR_NOOP("Bulleted list"), description: QT_TR_NOOP("Multi-line list block"), icon: "•",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "bullet unordered") },
        { type: "numbered", label: QT_TR_NOOP("Numbered list"), description: QT_TR_NOOP("Ordered list item"), icon: "1.",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "ordered") },
        { type: "todo", label: QT_TR_NOOP("To-do"), description: QT_TR_NOOP("Checkbox item"), icon: "☑️",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "task checkbox") },
        { type: "date", label: QT_TR_NOOP("Date"), description: QT_TR_NOOP("Insert a date"), icon: "📅",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "day") },
        { type: "datetime", label: QT_TR_NOOP("Date/Time"), description: QT_TR_NOOP("Insert a date with optional time"), icon: "🕒",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "time") },
        { type: "now", label: QT_TR_NOOP("Now"), description: QT_TR_NOOP("Insert current date and time"), icon: "⏱",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "timestamp") },
        { type: "chat", label: QT_TR_NOOP("Chat"), description: QT_TR_NOOP("Ask an LLM about this page"), icon: "AI",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "ai llm") },
        { type: "image", label: QT_TR_NOOP("Image"), description: QT_TR_NOOP("Upload an image"), icon: "🖼",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "picture photo") },
        { type: "columns", count: 2, label: QT_TR_NOOP("2 columns"), description: QT_TR_NOOP("Side-by-side columns"), icon: "▦",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "two") },
        { type: "columns", count: 3, label: QT_TR_NOOP("3 columns"), description: QT_TR_NOOP("Three columns"), icon: "▦",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "three") },
        { type: "table", rows: 3, columns: 3, label: QT_TR_NOOP("Table"), description: QT_TR_NOOP("Spreadsheet-style table"), icon: "▦",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "grid spreadsheet") },
        { type: "kanban", label: QT_TR_NOOP("Kanban"), description: QT_TR_NOOP("Drag-and-drop board"), icon: "🗂",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "board") },
        { type: "recurring", label: QT_TR_NOOP("Recurring List"), description: QT_TR_NOOP("Reusable checklist, e.g. shopping"), icon: "🛒",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "reusable list shopping list grocery list") },
        { type: "calendar", view: "month", label: QT_TR_NOOP("Calendar"), description: QT_TR_NOOP("Month calendar with a list for each day"), icon: "🗓",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "month planner schedule") },
        { type: "calendar", view: "week", label: QT_TR_NOOP("Calendar week"), description: QT_TR_NOOP("This week, with a list for each day"), icon: "🗓",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "week planner weekly") },
        { type: "calendar", view: "year", label: QT_TR_NOOP("Calendar year"), description: QT_TR_NOOP("All twelve months of this year"), icon: "🗓",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "year annual yearly") },
        { type: "code", label: QT_TR_NOOP("Code"), description: QT_TR_NOOP("Code block"), icon: "💻",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "snippet") },
        { type: "quote", label: QT_TR_NOOP("Quote"), description: QT_TR_NOOP("Block quote"), icon: "❝",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "blockquote") },
        { type: "divider", label: QT_TR_NOOP("Divider"), description: QT_TR_NOOP("Horizontal line"), icon: "—",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "rule separator hr") },
        { type: "toggle", label: QT_TR_NOOP("Toggle"), description: QT_TR_NOOP("Collapsible content"), icon: "▶",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "collapse details") },
        { type: "page", label: QT_TR_NOOP("Page"), description: QT_TR_NOOP("Link to or create a page"), icon: "🔗",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "subpage") },
        { type: "pageTemplate", label: QT_TR_NOOP("Page from Template"), description: QT_TR_NOOP("Create a subpage from a template"), icon: "📋",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "template") },
        { type: "workspaceFile", folder: false, link: false, label: QT_TR_NOOP("File"), description: QT_TR_NOOP("Copy a file into the workspace and link it"), icon: "📎",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "attach") },
        { type: "workspaceFile", folder: true, link: false, label: QT_TR_NOOP("Folder"), description: QT_TR_NOOP("Copy a folder into the workspace and link it"), icon: "📁",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "directory") },
        { type: "workspaceFile", folder: false, link: true, label: QT_TR_NOOP("File link"), description: QT_TR_NOOP("Link a file in place (this device only)"), icon: "↗",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "file shortcut") },
        { type: "workspaceFile", folder: true, link: true, label: QT_TR_NOOP("Folder link"), description: QT_TR_NOOP("Link a folder in place (this device only)"), icon: "↗",
          keywords: QT_TRANSLATE_NOOP("SlashMenuKeywords", "folder shortcut") }
    ]
    // Workspace file commands need an open workspace folder.
    readonly property bool workspaceFilesAvailable: !!DataStore && DataStore.workspaceFolder.toString().length > 0
    // The REPL providers that can run here (SchemeReplController.providers, already filtered by
    // availability and editability); each becomes one `repl` command after "Code" that carries
    // its provider ID and fence. `repl` (the type) always matches as a search term, untranslated.
    // An external provider that cannot run yet (not trusted, interpreter missing) stays listed,
    // greyed out, with the reason in place of its description; choosing it does nothing.
    property var replProviders: []
    readonly property var replCommands: replProviders.map(p => ({
        type: "repl", providerId: p.id, fence: p.fence, label: p.label,
        description: p.available ? p.description : (p.unavailableReason || p.description),
        disabled: !p.available, icon: "λ", keywords: p.keywords }))
    // Editors that cannot run some commands (e.g. the Markdown editor) hide them by type.
    property var excludedCommandTypes: []
    readonly property var availableCommands: {
        const base = commands.filter(cmd => cmd.type !== "workspaceFile" || workspaceFilesAvailable)
        const at = base.findIndex(cmd => cmd.type === "code")
        const all = at < 0 ? base.concat(replCommands)
                           : base.slice(0, at + 1).concat(replCommands, base.slice(at + 1))
        return all.filter(cmd => excludedCommandTypes.indexOf(cmd.type) < 0)
    }

    property var filteredCommands: availableCommands

    // Chooses a command unless it is shown greyed out (a REPL provider that cannot run yet).
    function choose(cmd) {
        if (!cmd || cmd.disabled) return
        root.commandSelected(cmd)
        root.close()
    }

    function clamp(value, minValue, maxValue) {
        return Math.max(minValue, Math.min(value, maxValue))
    }

    function keyboardTopY() {
        const kb = Qt.inputMethod.keyboardRectangle
        if (!Qt.inputMethod.visible || !kb || kb.height <= 0) {
            return parent ? parent.height : 0
        }
        if (kb.y > 0) {
            return kb.y
        }
        return parent ? (parent.height - kb.height) : 0
    }

    function updatePosition() {
        if (!parent) return

        const margin = ThemeManager.spacingSmall
        const maxX = parent.width - root.width - margin
        const maxY = keyboardTopY() - root.height - margin

        const desiredTopY = root._isMobile ? (root.desiredY - root.height) : root.desiredY
        root.x = clamp(root.desiredX, margin, Math.max(margin, maxX))
        root.y = clamp(desiredTopY, margin, Math.max(margin, maxY))
    }
    
    function displayLabel(cmd) {
        return qsTranslate("SlashMenu", cmd.label)
    }

    function displayDescription(cmd) {
        return cmd.description ? qsTranslate("SlashMenu", cmd.description) : ""
    }

    function searchTerms(cmd) {
        const keywords = cmd.keywords || ""
        const translated = keywords ? qsTranslate("SlashMenuKeywords", keywords) : ""
        return (keywords + " " + translated).toLowerCase().split(/\s+/).filter(term => term.length > 0)
    }

    // Pure: whether a command matches a lower-cased filter, in English or the UI language.
    function commandMatches(cmd, lower) {
        const keywordText = " " + searchTerms(cmd).join(" ")
        return cmd.label.toLowerCase().includes(lower)
            || displayLabel(cmd).toLowerCase().includes(lower)
            || cmd.type.toLowerCase().includes(lower)
            || keywordText.includes(" " + lower)
    }

    function updateFilteredCommands() {
        if (filterText.length === 0) {
            filteredCommands = availableCommands
        } else {
            const lower = filterText.toLowerCase()
            filteredCommands = availableCommands.filter(cmd => commandMatches(cmd, lower))
        }
        commandList.currentIndex = 0
    }
    
    width: 280
    height: Math.min(filteredCommands.length * 44 + 54, 340)
    padding: ThemeManager.spacingSmall
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onDesiredXChanged: updatePosition()
    onDesiredYChanged: updatePosition()
    onWidthChanged: updatePosition()
    onHeightChanged: updatePosition()

    Connections {
        target: Qt.inputMethod
        function onVisibleChanged() { root.updatePosition() }
        function onKeyboardRectangleChanged() { root.updatePosition() }
    }
    
    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusMedium
    }
    
    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingSmall

        ListView {
            id: commandList
            objectName: "slashMenuCommandList"

            Layout.fillWidth: true
            Layout.fillHeight: true
            model: filteredCommands
            clip: true
            currentIndex: 0
            spacing: 2
            leftMargin: ThemeManager.spacingSmall
            rightMargin: ThemeManager.spacingSmall

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            delegate: Rectangle {
                id: commandDelegate
                width: commandList.width - commandList.leftMargin - commandList.rightMargin
                height: Math.max(44, commandRow.implicitHeight + ThemeManager.spacingSmall * 2)
                radius: ThemeManager.radiusSmall
                color: commandList.currentIndex === index || delegateMouseArea.containsMouse
                       ? ThemeManager.surfaceHover : "transparent"

                RowLayout {
                    id: commandRow
                    opacity: modelData.disabled ? 0.5 : 1.0
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: ThemeManager.spacingSmall
                    anchors.rightMargin: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    // Icon
                    Rectangle {
                        width: 28
                        height: 28
                        Layout.alignment: Qt.AlignVCenter
                        radius: ThemeManager.radiusSmall
                        color: ThemeManager.surfaceHover

                        Text {
                            anchors.centerIn: parent
                            text: modelData.icon
                            color: ThemeManager.text
                            font.pixelSize: 14
                        }
                    }

                    // Label and description
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Layout.alignment: Qt.AlignVCenter

                        Text {
                            text: qsTranslate("SlashMenu", modelData.label)
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                        }

                        Text {
                            text: modelData.description ? qsTranslate("SlashMenu", modelData.description) : ""
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                        }
                    }
                }

                MouseArea {
                    id: delegateMouseArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor

                    onEntered: commandList.currentIndex = index

                    onClicked: root.choose(modelData)
                }
            }

            Keys.onUpPressed: {
                if (currentIndex > 0) currentIndex--
            }

            Keys.onDownPressed: {
                if (currentIndex < count - 1) currentIndex++
            }

            Keys.onReturnPressed: {
                if (currentIndex >= 0 && currentIndex < filteredCommands.length) {
                    root.choose(filteredCommands[currentIndex])
                }
            }

            Keys.onEscapePressed: root.close()
        }

        TextField {
            id: filterInput
            objectName: "slashMenuFilterInput"
            Layout.fillWidth: true
            placeholderText: qsTr("Type to filter...")
            selectByMouse: true
            color: ThemeManager.text
            placeholderTextColor: ThemeManager.textMuted

            background: Rectangle {
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surfaceHover
                border.width: 1
                border.color: ThemeManager.border
            }

            onTextChanged: {
                if (text !== root.filterText) {
                    root.filterText = text
                }
            }

            Keys.onUpPressed: commandList.currentIndex = Math.max(0, commandList.currentIndex - 1)
            Keys.onDownPressed: commandList.currentIndex = Math.min(commandList.count - 1, commandList.currentIndex + 1)

            Keys.onReturnPressed: {
                if (commandList.currentIndex >= 0 && commandList.currentIndex < filteredCommands.length) {
                    root.choose(filteredCommands[commandList.currentIndex])
                }
            }

            Keys.onEscapePressed: root.close()
        }
    }
    
    onFilterTextChanged: {
        updateFilteredCommands()
        if (filterInput.text !== filterText) {
            filterInput.text = filterText
        }
    }
    
    onOpened: {
        updatePosition()
        filterInput.text = filterText
        filterInput.forceActiveFocus()
    }
}
