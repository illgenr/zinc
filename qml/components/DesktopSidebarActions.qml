import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Item {
    id: root

    property bool collapsed: false
    property string sortMode: "alphabetical" // "alphabetical" | "updatedAt" | "createdAt"
    property bool canCreate: true

    signal newPageRequested()
    signal findRequested()
    signal newNotebookRequested()
    signal sortModeRequested(string mode)

    readonly property int _buttonHeight: 32

    implicitHeight: root.collapsed
        ? 0
        : (root._buttonHeight * 2 + ThemeManager.spacingSmall)

    ColumnLayout {
        id: desktopActionsColumn
        anchors.fill: parent
        spacing: ThemeManager.spacingSmall

        RowLayout {
            objectName: "desktopRowTop"
            Layout.fillWidth: true
            Layout.preferredHeight: root._buttonHeight
            spacing: ThemeManager.spacingSmall
            visible: !root.collapsed

            Rectangle {
                objectName: "desktopNewPageButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: newPageMouse.containsMouse || newPageMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border
                opacity: root.canCreate ? 1.0 : 0.45

                Text {
                    anchors.centerIn: parent
                    text: "🗎 New Page"
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                    elide: Text.ElideRight
                }

                ToolTip.visible: newPageMouse.containsMouse
                ToolTip.text: "New page (Ctrl+N)"

                Accessible.name: "New Page"

                MouseArea {
                    id: newPageMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    enabled: root.canCreate
                    onClicked: root.newPageRequested()
                }
            }

            Rectangle {
                objectName: "desktopFindButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: findMouse.containsMouse || findMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: "🔍"
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }

                    Text {
                        text: "Find"
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                        elide: Text.ElideRight
                    }
                }

                ToolTip.visible: findMouse.containsMouse
                ToolTip.text: "Find (Ctrl+F)"

                Accessible.name: "Find"

                MouseArea {
                    id: findMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.findRequested()
                }
            }
        }

        RowLayout {
            objectName: "desktopRowBottom"
            Layout.fillWidth: true
            Layout.preferredHeight: root._buttonHeight
            spacing: ThemeManager.spacingSmall
            visible: !root.collapsed

            Rectangle {
                objectName: "desktopNewNotebookButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: newNotebookMouse.containsMouse || newNotebookMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border
                opacity: root.canCreate ? 1.0 : 0.45

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: "📁"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        text: "New Notebook"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        elide: Text.ElideRight
                    }
                }

                ToolTip.visible: newNotebookMouse.containsMouse
                ToolTip.text: "New notebook"

                Accessible.name: "New Notebook"

                MouseArea {
                    id: newNotebookMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    enabled: root.canCreate
                    onClicked: root.newNotebookRequested()
                }
            }

            Item {
                objectName: "desktopSortCollapseGroup"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight

                RowLayout {
                    anchors.fill: parent
                    spacing: ThemeManager.spacingSmall

                    Rectangle {
                        objectName: "desktopSortButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: root._buttonHeight
                        radius: ThemeManager.radiusMedium
                        color: sortMouse.containsMouse || sortMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                        border.width: 1
                        border.color: ThemeManager.border

                        RowLayout {
                            anchors.centerIn: parent
                            spacing: ThemeManager.spacingSmall

                            Text {
                                text: "⇅"
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                            }

                            Text {
                                text: "Sort"
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                                elide: Text.ElideRight
                            }
                        }

                        Accessible.name: "Sort"

                        MouseArea {
                            id: sortMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: sortMenu.popup()
                        }

                        Menu {
                            id: sortMenu
                            modal: true

                            MenuItem {
                                text: "Alphabetical"
                                checkable: true
                                checked: root.sortMode === "alphabetical"
                                onTriggered: root.sortModeRequested("alphabetical")
                            }
                            MenuItem {
                                text: "Updated at"
                                checkable: true
                                checked: root.sortMode === "updatedAt"
                                onTriggered: root.sortModeRequested("updatedAt")
                            }
                            MenuItem {
                                text: "Created at"
                                checkable: true
                                checked: root.sortMode === "createdAt"
                                onTriggered: root.sortModeRequested("createdAt")
                            }
                        }
                    }
                }
            }
        }
    }
}
