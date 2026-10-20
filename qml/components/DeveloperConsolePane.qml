import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import Zinc 1.0

Rectangle {
    id: root

    property var controller: null
    readonly property var activeController: controller ? controller : localConsoleController
    property bool resizable: true
    property bool poppedOut: false
    property int minimumPaneHeight: 160
    property int maximumPaneHeight: 520
    property real resizeStartHeight: 0
    property bool debugFlagsExpanded: false
    readonly property var debugFlags: [
        { label: QT_TR_NOOP("Attachments"), flag: "--debug-attachments" },
        { label: QT_TR_NOOP("Sync"), flag: "--debug-sync" },
        { label: QT_TR_NOOP("UI"), flag: "--debug-ui" },
        { label: QT_TR_NOOP("Search UI"), flag: "--debug-search-ui" },
        { label: QT_TR_NOOP("Sync UI"), flag: "--debug-sync-ui" },
        { label: QT_TR_NOOP("Window geometry"), flag: "--debug-window-geometry" },
        { label: QT_TR_NOOP("Kanban"), flag: "--debug-kanban" },
        { label: QT_TR_NOOP("Network API"), flag: "--debug-network-api" }
    ]

    signal closeRequested()
    signal popOutRequested(bool popOut)

    color: ThemeManager.surface
    border.color: ThemeManager.border
    implicitHeight: 240

    function focusCommandInput() {
        tabBar.currentIndex = 0
        consoleInput.forceActiveFocus()
    }

    function scrollConsoleToBottom() {
        const bar = consoleScroll.ScrollBar.vertical
        if (bar) bar.position = Math.max(0, 1 - bar.size)
    }

    function scrollLogToBottom() {
        const bar = logScroll.ScrollBar.vertical
        if (bar) bar.position = Math.max(0, 1 - bar.size)
    }

    function scrollByPage(scrollView, direction) {
        const bar = scrollView.ScrollBar.vertical
        if (!bar) return
        const page = Math.max(0.05, bar.size * 0.9)
        bar.position = Math.max(0, Math.min(1 - bar.size, bar.position + direction * page))
    }

    function handleScrollKey(event, scrollView, scrollToBottom) {
        if (event.key === Qt.Key_PageDown) {
            scrollByPage(scrollView, 1)
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_PageUp) {
            scrollByPage(scrollView, -1)
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_Home) {
            const bar = scrollView.ScrollBar.vertical
            if (bar) bar.position = 0
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_End) {
            scrollToBottom()
            event.accepted = true
        }
    }

    function submitCommand() {
        const command = consoleInput.text.trim()
        if (command === "") return
        root.activeController.runCommand(command)
        consoleInput.text = ""
    }

    DeveloperConsoleController {
        id: localConsoleController
        dataStore: DataStore
    }

    Component.onCompleted: {
        root.activeController.initializeDebugFlagsFromArguments(Qt.application.arguments)
    }

    Timer {
        interval: 1000
        running: autoRefreshCheck.checked && root.visible
        repeat: true
        triggeredOnStart: true
        onTriggered: root.activeController.refreshLog()
    }

    Rectangle {
        id: resizeHandle
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: root.resizable ? 8 : 0
        visible: root.resizable
        color: resizeMouse.containsMouse || resizeMouse.pressed ? ThemeManager.border : "transparent"

        Rectangle {
            anchors.centerIn: parent
            width: 48
            height: 2
            radius: 1
            color: ThemeManager.textMuted
        }

        MouseArea {
            id: resizeMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.SizeVerCursor
            onPressed: root.resizeStartHeight = root.height
            onPositionChanged: function(mouse) {
                if (!pressed) return
                root.height = Math.max(root.minimumPaneHeight,
                                       Math.min(root.maximumPaneHeight, root.resizeStartHeight - mouse.y))
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: root.resizable ? resizeHandle.height : 0
        spacing: 0

        Flow {
            id: toolbarFlow
            Layout.fillWidth: true
            Layout.leftMargin: ThemeManager.spacingSmall
            Layout.rightMargin: ThemeManager.spacingSmall
            Layout.topMargin: ThemeManager.spacingTiny
            Layout.bottomMargin: ThemeManager.spacingTiny
            Layout.preferredHeight: childrenRect.height
            spacing: ThemeManager.spacingSmall

            TabBar {
                id: tabBar
                objectName: "consoleTabs"
                width: 140
                height: 32

                TabButton {
                    text: qsTr("Console")
                    width: 78
                    height: 32
                }
                TabButton {
                    text: qsTr("Log")
                    width: 56
                    height: 32
                    onClicked: root.activeController.refreshLog()
                }
            }

            CheckBox {
                id: autoRefreshCheck
                width: 128
                height: 32
                visible: tabBar.currentIndex === 1
                text: qsTr("Auto-refresh")
                contentItem: Text {
                    text: autoRefreshCheck.text
                    color: ThemeManager.text
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: autoRefreshCheck.indicator.width + autoRefreshCheck.spacing
                }
                indicator: Rectangle {
                    implicitWidth: 18
                    implicitHeight: 18
                    x: autoRefreshCheck.leftPadding
                    y: parent.height / 2 - height / 2
                    radius: ThemeManager.radiusSmall
                    color: autoRefreshCheck.checked ? ThemeManager.accent : ThemeManager.background
                    border.color: autoRefreshCheck.activeFocus ? ThemeManager.accent : ThemeManager.border

                    Text {
                        anchors.centerIn: parent
                        text: autoRefreshCheck.checked ? "✓" : ""
                        color: "white"
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }
                }
            }

            Button {
                width: 82
                height: 32
                visible: tabBar.currentIndex === 1
                text: qsTr("Refresh")
                onClicked: root.activeController.refreshLog()
            }

            ToolButton {
                id: debugFlagsToggle
                width: 118
                height: 32
                visible: tabBar.currentIndex === 1
                text: (root.debugFlagsExpanded ? "▾ " : "▸ ") + qsTr("Debug flags")
                onClicked: root.debugFlagsExpanded = !root.debugFlagsExpanded
                contentItem: Text {
                    text: debugFlagsToggle.text
                    color: ThemeManager.text
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: ThemeManager.fontSizeSmall
                }
                background: Rectangle {
                    color: debugFlagsToggle.hovered ? ThemeManager.surfaceHover : ThemeManager.surface
                    border.color: ThemeManager.border
                    radius: ThemeManager.radiusSmall
                }
            }

            ToolButton {
                text: root.poppedOut ? "↙" : "↗"
                width: 32
                height: 32
                onClicked: root.popOutRequested(!root.poppedOut)
                contentItem: Text {
                    text: parent.text
                    color: ThemeManager.text
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    font.pixelSize: ThemeManager.fontSizeNormal
                }
                ToolTip.visible: hovered
                ToolTip.text: root.poppedOut ? qsTr("Dock console") : qsTr("Pop out console")
            }

            ToolButton {
                text: "×"
                width: 32
                height: 32
                onClicked: root.closeRequested()
                contentItem: Text {
                    text: parent.text
                    color: ThemeManager.text
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    font.pixelSize: ThemeManager.fontSizeLarge
                }
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Close")
            }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabBar.currentIndex

            ColumnLayout {
                spacing: ThemeManager.spacingSmall

                ScrollView {
                    id: consoleScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    TextArea {
                        id: consoleOutput
                        readOnly: true
                        activeFocusOnPress: true
                        wrapMode: TextEdit.Wrap
                        text: root.activeController.consoleText
                        color: ThemeManager.text
                        selectedTextColor: "white"
                        selectionColor: ThemeManager.accent
                        font.family: ThemeManager.monoFontFamily
                        font.pixelSize: ThemeManager.fontSizeSmall
                        background: Rectangle { color: ThemeManager.background }

                        onTextChanged: {
                            cursorPosition = length
                            Qt.callLater(root.scrollConsoleToBottom)
                        }

                        Keys.onPressed: function(event) {
                            root.handleScrollKey(event, consoleScroll, root.scrollConsoleToBottom)
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: ThemeManager.spacingSmall
                    Layout.rightMargin: ThemeManager.spacingSmall
                    Layout.topMargin: ThemeManager.spacingSmall
                    Layout.bottomMargin: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingSmall

                    Label {
                        text: ">"
                        color: ThemeManager.textSecondary
                        font.family: ThemeManager.monoFontFamily
                    }

                    TextField {
                        id: consoleInput
                        objectName: "consoleCommandInput"
                        Layout.fillWidth: true
                        placeholderText: qsTr("Command")
                        color: ThemeManager.text
                        placeholderTextColor: ThemeManager.textPlaceholder
                        font.family: ThemeManager.monoFontFamily
                        background: Rectangle {
                            color: ThemeManager.background
                            border.color: consoleInput.activeFocus ? ThemeManager.accent : ThemeManager.border
                            radius: ThemeManager.radiusSmall
                        }
                        onAccepted: root.submitCommand()
                    }

                    Button {
                        text: qsTr("Run")
                        onClicked: root.submitCommand()
                    }
                }
            }

            ColumnLayout {
                spacing: ThemeManager.spacingSmall

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: ThemeManager.spacingSmall
                    Layout.rightMargin: ThemeManager.spacingSmall
                    Layout.topMargin: ThemeManager.spacingSmall
                    spacing: ThemeManager.spacingTiny

                    Flow {
                        Layout.fillWidth: true
                        Layout.preferredHeight: visible ? childrenRect.height : 0
                        visible: root.debugFlagsExpanded
                        spacing: ThemeManager.spacingSmall

                        Repeater {
                            model: root.debugFlags

                            CheckBox {
                                id: debugFlagCheck
                                width: Math.min(190, Math.max(130, implicitWidth + ThemeManager.spacingSmall))
                                height: 30
                                text: qsTr(modelData.label)
                                checked: root.activeController.debugFlagRevision >= 0
                                    && root.activeController.debugFlagEnabled(modelData.flag)
                                onToggled: root.activeController.setDebugFlagEnabled(modelData.flag, checked)
                                contentItem: Text {
                                    text: debugFlagCheck.text
                                    color: ThemeManager.text
                                    verticalAlignment: Text.AlignVCenter
                                    leftPadding: debugFlagCheck.indicator.width + debugFlagCheck.spacing
                                    elide: Text.ElideRight
                                }
                                indicator: Rectangle {
                                    implicitWidth: 18
                                    implicitHeight: 18
                                    x: debugFlagCheck.leftPadding
                                    y: parent.height / 2 - height / 2
                                    radius: ThemeManager.radiusSmall
                                    color: debugFlagCheck.checked ? ThemeManager.accent : ThemeManager.background
                                    border.color: debugFlagCheck.activeFocus ? ThemeManager.accent : ThemeManager.border

                                    Text {
                                        anchors.centerIn: parent
                                        text: debugFlagCheck.checked ? "✓" : ""
                                        color: "white"
                                        font.pixelSize: ThemeManager.fontSizeSmall
                                    }
                                }
                            }
                        }
                    }
                }

                ScrollView {
                    id: logScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    TextArea {
                        id: logOutput
                        readOnly: true
                        activeFocusOnPress: true
                        wrapMode: TextEdit.Wrap
                        text: root.activeController.logText
                        color: ThemeManager.text
                        selectedTextColor: "white"
                        selectionColor: ThemeManager.accent
                        font.family: ThemeManager.monoFontFamily
                        font.pixelSize: ThemeManager.fontSizeSmall
                        background: Rectangle { color: ThemeManager.background }

                        onTextChanged: {
                            cursorPosition = length
                            Qt.callLater(root.scrollLogToBottom)
                        }

                        Keys.onPressed: function(event) {
                            root.handleScrollKey(event, logScroll, root.scrollLogToBottom)
                        }
                    }
                }
            }
        }
    }
}
