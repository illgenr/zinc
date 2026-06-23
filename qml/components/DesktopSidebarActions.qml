import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Item {
    id: root

    property bool collapsed: false
    property string sortMode: "alphabetical" // "alphabetical" | "updatedAt" | "createdAt"
    property bool canCreate: true
    property bool debugResizeLogging: false

    signal newPageRequested()
    signal findRequested()
    signal graphRequested()
    signal newNotebookRequested()
    signal sortModeRequested(string mode)

    readonly property int _buttonHeight: 32
    readonly property int _buttonHorizontalPadding: ThemeManager.spacingSmall
    readonly property int _iconToLabelSpacing: ThemeManager.spacingSmall

    function _labelMinButtonWidth(iconWidth, labelWidth) {
        return root._buttonHorizontalPadding * 2
            + iconWidth
            + root._iconToLabelSpacing
            + labelWidth
    }

    FontMetrics {
        id: normalLabelMetrics
        font.pixelSize: ThemeManager.fontSizeNormal
    }

    FontMetrics {
        id: smallLabelMetrics
        font.pixelSize: ThemeManager.fontSizeSmall
    }

    readonly property real _newPageMinButtonWidth: root._labelMinButtonWidth(
        newPageIcon.implicitWidth,
        Math.ceil(normalLabelMetrics.advanceWidth("New Page")))
    readonly property real _findMinButtonWidth: root._labelMinButtonWidth(
        findIcon.implicitWidth,
        Math.ceil(smallLabelMetrics.advanceWidth("Find")))
    readonly property real _graphMinButtonWidth: root._labelMinButtonWidth(
        graphIcon.implicitWidth,
        Math.ceil(smallLabelMetrics.advanceWidth("Graph")))
    readonly property real _newNotebookMinButtonWidth: root._labelMinButtonWidth(
        newNotebookIcon.implicitWidth,
        Math.ceil(normalLabelMetrics.advanceWidth("New Notebook")))
    readonly property real _sortMinButtonWidth: root._labelMinButtonWidth(
        sortIcon.implicitWidth,
        Math.ceil(normalLabelMetrics.advanceWidth("Sort")))
    property double _lastResizeLogMs: 0

    function _debugLogResizeState(source) {
        if (!root.debugResizeLogging) return
        const now = Date.now()
        const deltaMs = root._lastResizeLogMs > 0 ? (now - root._lastResizeLogMs) : 0
        root._lastResizeLogMs = now
        console.log("SIDEBAR_RESIZE:",
                    source,
                    "dtMs=" + deltaMs,
                    "newPage=", Math.round(newPageButton.width), "/", Math.round(root._newPageMinButtonWidth), "visible=", newPageLabel.visible,
                    "find=", Math.round(findButton.width), "/", Math.round(root._findMinButtonWidth), "visible=", findLabel.visible,
                    "graph=", Math.round(graphButton.width), "/", Math.round(root._graphMinButtonWidth), "visible=", graphLabel.visible,
                    "newNotebook=", Math.round(newNotebookButton.width), "/", Math.round(root._newNotebookMinButtonWidth), "visible=", newNotebookLabel.visible,
                    "sort=", Math.round(sortButton.width), "/", Math.round(root._sortMinButtonWidth), "visible=", sortLabel.visible)
    }

    implicitHeight: root.collapsed
        ? 0
        : (root._buttonHeight * 2 + ThemeManager.spacingSmall)

    onWidthChanged: _debugLogResizeState("rootWidthChanged")
    onCollapsedChanged: _debugLogResizeState("collapsedChanged")
    Component.onCompleted: _debugLogResizeState("componentCompleted")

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
                id: newPageButton
                objectName: "desktopNewPageButton"
                onWidthChanged: root._debugLogResizeState("newPageWidthChanged")
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: newPageMouse.containsMouse || newPageMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border
                opacity: root.canCreate ? 1.0 : 0.45

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        id: newPageIcon
                        text: "🗎"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        id: newPageLabel
                        text: "New Page"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        visible: newPageButton.width >= root._newPageMinButtonWidth
                        onVisibleChanged: root._debugLogResizeState("newPageLabelVisibleChanged")
                    }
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
                id: findButton
                objectName: "desktopFindButton"
                onWidthChanged: root._debugLogResizeState("findWidthChanged")
                Layout.fillWidth: true
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: findMouse.containsMouse || findMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        id: findIcon
                        text: "🔍"
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }

                    Text {
                        id: findLabel
                        text: "Find"
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                        visible: findButton.width >= root._findMinButtonWidth
                        onVisibleChanged: root._debugLogResizeState("findLabelVisibleChanged")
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
                id: newNotebookButton
                objectName: "desktopNewNotebookButton"
                onWidthChanged: root._debugLogResizeState("newNotebookWidthChanged")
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
                        id: newNotebookIcon
                        text: "📁"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        id: newNotebookLabel
                        text: "New Notebook"
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        visible: newNotebookButton.width >= root._newNotebookMinButtonWidth
                        onVisibleChanged: root._debugLogResizeState("newNotebookLabelVisibleChanged")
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
                        id: graphButton
                        objectName: "desktopGraphButton"
                        onWidthChanged: root._debugLogResizeState("graphWidthChanged")
                        Layout.fillWidth: true
                        Layout.preferredHeight: root._buttonHeight
                        radius: ThemeManager.radiusMedium
                        color: graphMouse.containsMouse || graphMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover

                        RowLayout {
                            anchors.centerIn: parent
                            spacing: ThemeManager.spacingSmall

                            Text {
                                id: graphIcon
                                text: "⌁"
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                            }

                            Text {
                                id: graphLabel
                                text: "Graph"
                                color: ThemeManager.textMuted
                                font.pixelSize: ThemeManager.fontSizeSmall
                                visible: graphButton.width >= root._graphMinButtonWidth
                                onVisibleChanged: root._debugLogResizeState("graphLabelVisibleChanged")
                            }
                        }

                        ToolTip.visible: graphMouse.containsMouse
                        ToolTip.text: "Page graph"

                        Accessible.name: "Page Graph"

                        MouseArea {
                            id: graphMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.graphRequested()
                        }
                    }

                    Rectangle {
                        id: sortButton
                        objectName: "desktopSortButton"
                        onWidthChanged: root._debugLogResizeState("sortWidthChanged")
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
                                id: sortIcon
                                text: "⇅"
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                            }

                            Text {
                                id: sortLabel
                                text: "Sort"
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                                visible: sortButton.width >= root._sortMinButtonWidth
                                onVisibleChanged: root._debugLogResizeState("sortLabelVisibleChanged")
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
