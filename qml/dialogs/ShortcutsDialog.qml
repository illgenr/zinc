import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Dialog {
    id: root

    title: "Keyboard shortcuts"
    anchors.centerIn: parent
    modal: true
    standardButtons: Dialog.Close

    property bool isMobile: Qt.platform.os === "android" || parent.width < 600
    width: isMobile ? parent.width * 0.95 : Math.min(560, parent.width * 0.9)
    height: isMobile ? parent.height * 0.9 : Math.min(520, parent.height * 0.85)

    onOpened: Qt.callLater(() => shortcutSearch.forceActiveFocus())

    readonly property var shortcuts: [
        { key: ShortcutPreferences.newPageShortcut, desc: "New page" },
        { key: ShortcutPreferences.findShortcut, desc: "Find" },
        { key: ShortcutPreferences.increaseLayoutSizeShortcut, desc: "Increase layout size" },
        { key: ShortcutPreferences.decreaseLayoutSizeShortcut, desc: "Decrease layout size" },
        { key: ShortcutPreferences.toggleSidebarShortcut, desc: "Toggle sidebar" },
        { key: ShortcutPreferences.focusPageTreeShortcut, desc: "Show/hide page tree" },
        { key: ShortcutPreferences.openZincMenuShortcut, desc: "Open Zinc menu" },
        { key: ShortcutPreferences.openSettingsShortcut, desc: "Open settings" },
        { key: ShortcutPreferences.focusConsoleShortcut, desc: "Toggle console / focus command input" },
        { key: ShortcutPreferences.navigateBackShortcut, desc: "Navigate back" },
        { key: ShortcutPreferences.navigateForwardShortcut, desc: "Navigate forward" },
        { key: ShortcutPreferences.navigateParentShortcut, desc: "Go to parent page" },
        { key: ShortcutPreferences.openCurrentPageInNewTabShortcut, desc: "Open current page in new tab" },
        { key: ShortcutPreferences.closeEditorTabShortcut, desc: "Close tab" },
        { key: ShortcutPreferences.reopenClosedEditorTabShortcut, desc: "Reopen last closed tab" },
        { key: ShortcutPreferences.previousEditorTabShortcut + " / " + ShortcutPreferences.nextEditorTabShortcut, desc: "Cycle tabs" },
        { key: ShortcutPreferences.boldShortcut, desc: "Bold (hybrid editor)" },
        { key: ShortcutPreferences.italicShortcut, desc: "Italic (hybrid editor)" },
        { key: ShortcutPreferences.underlineShortcut, desc: "Underline (hybrid editor)" },
        { key: ShortcutPreferences.linkShortcut, desc: "Insert link (hybrid editor)" },
        { key: ShortcutPreferences.toggleFormatBarShortcut, desc: "Toggle formatting bar (hybrid editor)" },
        { key: ShortcutPreferences.showShortcutHelpShortcut, desc: "Show this screen" },
        { key: "Shift+Enter", desc: "Insert newline in text blocks" },
        { key: "Alt+↑ / Alt+↓", desc: "Move block up/down" }
    ]

    readonly property var filteredShortcuts: {
        const query = shortcutSearch.text.trim().toLowerCase()
        return shortcuts.filter(row => row.desc.toLowerCase().includes(query)
                                || row.key.toLowerCase().includes(query))
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: isMobile ? 0 : 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusLarge
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingSmall

        TextField {
            id: shortcutSearch
            objectName: "shortcutSearch"
            Layout.fillWidth: true
            placeholderText: "Search shortcuts"
            color: ThemeManager.text
            placeholderTextColor: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeNormal
            selectByMouse: true
            background: Rectangle {
                color: ThemeManager.background
                border.color: shortcutSearch.activeFocus ? ThemeManager.accent : ThemeManager.border
                radius: ThemeManager.radiusSmall
            }
            Keys.onDownPressed: shortcutList.forceActiveFocus()
        }

        Text {
            visible: root.filteredShortcuts.length === 0
            text: "No shortcuts found"
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeNormal
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            id: shortcutList
            objectName: "shortcutList"

            clip: true
            focus: true
            activeFocusOnTab: true

            function scrollBy(delta) {
                ScrollBar.vertical.position = Math.max(0, Math.min(1 - ScrollBar.vertical.size, ScrollBar.vertical.position + delta))
            }

            Keys.onPressed: function(event) {
                if (event.key === Qt.Key_Tab && !(event.modifiers & Qt.ShiftModifier)) {
                    const closeButton = root.standardButton(Dialog.Close)
                    if (closeButton) {
                        event.accepted = true
                        closeButton.forceActiveFocus()
                    }
                    return
                }
                if (event.key === Qt.Key_Down) {
                    event.accepted = true
                    scrollBy(0.06)
                } else if (event.key === Qt.Key_Up) {
                    event.accepted = true
                    scrollBy(-0.06)
                } else if (event.key === Qt.Key_PageDown) {
                    event.accepted = true
                    scrollBy(ScrollBar.vertical.size)
                } else if (event.key === Qt.Key_PageUp) {
                    event.accepted = true
                    scrollBy(-ScrollBar.vertical.size)
                }
            }

            Item {
                width: shortcutList.availableWidth
                implicitHeight: column.implicitHeight + ThemeManager.spacingMedium * 2

                Column {
                    id: column

                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingMedium
                    spacing: ThemeManager.spacingSmall

                    Repeater {
                        model: root.filteredShortcuts

                        delegate: Rectangle {
                            width: column.width
                            height: row.implicitHeight + ThemeManager.spacingSmall * 2
                            radius: ThemeManager.radiusSmall
                            color: ThemeManager.background

                            RowLayout {
                                id: row
                                anchors.fill: parent
                                anchors.margins: ThemeManager.spacingSmall
                                spacing: ThemeManager.spacingMedium

                                Rectangle {
                                    Layout.preferredWidth: 140
                                    Layout.preferredHeight: 28
                                    radius: ThemeManager.radiusSmall
                                    color: ThemeManager.surfaceHover

                                    Text {
                                        anchors.centerIn: parent
                                        text: modelData.key
                                        color: ThemeManager.text
                                        font.family: ThemeManager.monoFontFamily
                                        font.pixelSize: ThemeManager.fontSizeSmall
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.desc
                                    color: ThemeManager.text
                                    font.pixelSize: ThemeManager.fontSizeNormal
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
