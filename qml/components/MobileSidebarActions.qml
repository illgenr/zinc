import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Item {
    id: root

    property string sortMode: "alphabetical" // "alphabetical" | "updatedAt" | "createdAt"
    property bool canCreate: true
    property bool sharedOnly: false

    signal newPageRequested()
    signal findRequested()
    signal todayRequested()
    signal newNotebookRequested()
    signal sortModeRequested(string mode)
    signal sharedOnlyToggled()

    readonly property int _buttonHeight: ThemeManager.mobileControlHeight

    implicitHeight: root._buttonHeight * 2 + ThemeManager.spacingSmall

    ColumnLayout {
        id: mobileActionsColumn
        anchors.fill: parent
        spacing: ThemeManager.spacingSmall

        RowLayout {
            objectName: "mobileRowTop"
            Layout.fillWidth: true
            Layout.preferredHeight: root._buttonHeight
            spacing: ThemeManager.spacingSmall

            Rectangle {
                objectName: "mobileNewPageButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: newPageMouse.pressed ? ThemeManager.accentHover : ThemeManager.accent
                opacity: root.canCreate ? 1.0 : 0.45

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    DocumentIcon {
                        color: "white"
                        pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        text: qsTr("New Page")
                        color: "white"
                        font.pixelSize: ThemeManager.fontSizeNormal
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                }

                Accessible.name: qsTr("New Page")

                MouseArea {
                    id: newPageMouse
                    anchors.fill: parent
                    enabled: root.canCreate
                    onClicked: root.newPageRequested()
                }
            }

            Rectangle {
                objectName: "mobileTodayButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: todayMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
                opacity: root.canCreate ? 1.0 : 0.45

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: "📅"
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        text: qsTr("Today")
                        color: ThemeManager.text
                        font.weight: Font.Medium
                        font.pixelSize: ThemeManager.fontSizeNormal
                        elide: Text.ElideRight
                    }
                }

                Accessible.name: qsTr("Today")

                MouseArea {
                    id: todayMouse
                    anchors.fill: parent
                    enabled: root.canCreate
                    onClicked: root.todayRequested()
                }
            }

            Rectangle {
                objectName: "mobileFindButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: findMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: "🔍"
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        text: qsTr("Find")
                        color: ThemeManager.text
                        font.weight: Font.Medium
                        font.pixelSize: ThemeManager.fontSizeNormal
                        elide: Text.ElideRight
                    }
                }

                Accessible.name: qsTr("Find")

                MouseArea {
                    id: findMouse
                    anchors.fill: parent
                    onClicked: root.findRequested()
                }
            }
        }

        RowLayout {
            objectName: "mobileRowBottom"
            Layout.fillWidth: true
            Layout.preferredHeight: root._buttonHeight
            spacing: ThemeManager.spacingSmall

            Rectangle {
                objectName: "mobileNewNotebookButton"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: newNotebookMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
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
                        text: qsTr("New Notebook")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                }

                Accessible.name: qsTr("New Notebook")

                MouseArea {
                    id: newNotebookMouse
                    anchors.fill: parent
                    enabled: root.canCreate
                    onClicked: root.newNotebookRequested()
                }
            }

            Item {
                objectName: "mobileSortSharedGroup"
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight

                RowLayout {
                    anchors.fill: parent
                    spacing: ThemeManager.spacingSmall

                    Rectangle {
                        objectName: "mobileSortButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: root._buttonHeight
                        radius: ThemeManager.radiusMedium
                        color: sortMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surface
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
                                text: qsTr("Sort")
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                        }

                        Accessible.name: qsTr("Sort")

                        MouseArea {
                            id: sortMouse
                            anchors.fill: parent
                            onClicked: sortMenu.popup()
                        }

                        Menu {
                            id: sortMenu
                            modal: true

                            MenuItem {
                                text: qsTr("Alphabetical")
                                checkable: true
                                checked: root.sortMode === "alphabetical"
                                onTriggered: root.sortModeRequested("alphabetical")
                            }
                            MenuItem {
                                text: qsTr("Updated at")
                                checkable: true
                                checked: root.sortMode === "updatedAt"
                                onTriggered: root.sortModeRequested("updatedAt")
                            }
                            MenuItem {
                                text: qsTr("Created at")
                                checkable: true
                                checked: root.sortMode === "createdAt"
                                onTriggered: root.sortModeRequested("createdAt")
                            }
                        }
                    }

                    Rectangle {
                        objectName: "mobileSharedButton"
                        Layout.fillWidth: true
                        Layout.preferredHeight: root._buttonHeight
                        radius: ThemeManager.radiusMedium
                        color: sharedMouse.pressed
                            ? ThemeManager.surfaceActive
                            : (root.sharedOnly ? ThemeManager.surfaceHover : ThemeManager.surface)
                        border.width: 1
                        border.color: root.sharedOnly ? ThemeManager.accent : ThemeManager.border

                        RowLayout {
                            anchors.centerIn: parent
                            spacing: ThemeManager.spacingSmall

                            Text {
                                text: "⇄"
                                color: root.sharedOnly ? ThemeManager.accent : ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                            }

                            Text {
                                text: qsTr("Shared")
                                color: root.sharedOnly ? ThemeManager.accent : ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                        }

                        Accessible.role: Accessible.CheckBox
                        Accessible.name: qsTr("Shared only")
                        Accessible.checked: root.sharedOnly

                        MouseArea {
                            id: sharedMouse
                            anchors.fill: parent
                            onClicked: root.sharedOnlyToggled()
                        }
                    }
                }
            }
        }
    }
}
