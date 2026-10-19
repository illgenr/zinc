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
    readonly property bool _isMobile: Qt.platform.os === "android" || Qt.platform.os === "ios"
    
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
    
    property var commands: [
        { type: "paragraph", label: "Text", description: "Plain text paragraph", icon: "📝" },
        { type: "heading", level: 1, label: "Heading 1", description: "Large heading", icon: "H1", aliases: ["h1"] },
        { type: "heading", level: 2, label: "Heading 2", description: "Medium heading", icon: "H2", aliases: ["h2"] },
        { type: "heading", level: 3, label: "Heading 3", description: "Small heading", icon: "H3", aliases: ["h3"] },
        { type: "bulleted", label: "Bulleted list", description: "Multi-line list block", icon: "•" },
        { type: "numbered", label: "Numbered list", description: "Ordered list item", icon: "1." },
        { type: "todo", label: "To-do", description: "Checkbox item", icon: "☑️" },
        { type: "date", label: "Date", description: "Insert a date", icon: "📅" },
        { type: "datetime", label: "Date/Time", description: "Insert a date with optional time", icon: "🕒" },
        { type: "now", label: "Now", description: "Insert current date and time", icon: "⏱" },
        { type: "chat", label: "Chat", description: "Ask an LLM about this page", icon: "AI" },
        { type: "image", label: "Image", description: "Upload an image", icon: "🖼" },
        { type: "columns", count: 2, label: "2 columns", description: "Side-by-side columns", icon: "▦" },
        { type: "columns", count: 3, label: "3 columns", description: "Three columns", icon: "▦" },
        { type: "table", rows: 3, columns: 3, label: "Table", description: "Spreadsheet-style table", icon: "▦" },
        { type: "kanban", label: "Kanban", description: "Drag-and-drop board", icon: "🗂" },
        { type: "recurring", label: "Recurring List", description: "Reusable checklist, e.g. shopping", icon: "🛒", aliases: ["reusable list", "shopping list", "grocery list"] },
        { type: "code", label: "Code", description: "Code block", icon: "💻" },
        { type: "quote", label: "Quote", description: "Block quote", icon: "❝" },
        { type: "divider", label: "Divider", description: "Horizontal line", icon: "—" },
        { type: "toggle", label: "Toggle", description: "Collapsible content", icon: "▶" },
        { type: "page", label: "Page", description: "Link to or create a page", icon: "🔗" },
        { type: "pageTemplate", label: "Page from Template", description: "Create a subpage from a template", icon: "📋", aliases: ["template"] },
        { type: "workspaceFile", folder: false, link: false, label: "File", description: "Copy a file into the workspace and link it", icon: "📎" },
        { type: "workspaceFile", folder: true, link: false, label: "Folder", description: "Copy a folder into the workspace and link it", icon: "📁" },
        { type: "workspaceFile", folder: false, link: true, label: "File link", description: "Link a file in place (this device only)", icon: "↗" },
        { type: "workspaceFile", folder: true, link: true, label: "Folder link", description: "Link a folder in place (this device only)", icon: "↗" }
    ]
    // Workspace file commands need an open workspace folder.
    readonly property bool workspaceFilesAvailable: !!DataStore && DataStore.workspaceFolder.toString().length > 0
    // Editors that cannot run some commands (e.g. the Markdown editor) hide them by type.
    property var excludedCommandTypes: []
    readonly property var availableCommands: commands.filter(cmd =>
        (cmd.type !== "workspaceFile" || workspaceFilesAvailable) && excludedCommandTypes.indexOf(cmd.type) < 0)
    
    property var filteredCommands: availableCommands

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
    
    function updateFilteredCommands() {
        if (filterText.length === 0) {
            filteredCommands = availableCommands
        } else {
            let lower = filterText.toLowerCase()
            filteredCommands = availableCommands.filter(cmd =>
                cmd.label.toLowerCase().includes(lower) ||
                cmd.type.toLowerCase().includes(lower) ||
                (cmd.aliases || []).some(alias => alias.startsWith(lower))
            )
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
                            text: modelData.label
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                        }

                        Text {
                            text: modelData.description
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

                    onClicked: {
                        root.commandSelected(modelData)
                        root.close()
                    }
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
                    root.commandSelected(filteredCommands[currentIndex])
                    root.close()
                }
            }

            Keys.onEscapePressed: root.close()
        }

        TextField {
            id: filterInput
            objectName: "slashMenuFilterInput"
            Layout.fillWidth: true
            placeholderText: "Type to filter..."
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
                    root.commandSelected(filteredCommands[commandList.currentIndex])
                    root.close()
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
