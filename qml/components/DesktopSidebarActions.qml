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
    signal todayRequested()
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

    readonly property int _iconOnlyMinButtonWidth: 24

    function _iconOnlyButtonWidth(iconWidth) {
        return Math.max(root._iconOnlyMinButtonWidth, root._buttonHorizontalPadding * 2 + iconWidth)
    }

    // A primary button takes half its row, or more when its label needs it and the other
    // buttons still fit as icons; an even split alone hides long (e.g. Japanese) labels.
    function _primaryButtonWidth(labelMinWidth, rowWidth, othersIconOnlyWidth) {
        const half = (rowWidth - ThemeManager.spacingSmall) / 2
        return Math.ceil(Math.max(half, Math.min(labelMinWidth, rowWidth - othersIconOnlyWidth)))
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
        Math.ceil(normalLabelMetrics.advanceWidth(qsTr("New Page"))))
    readonly property real _findMinButtonWidth: root._labelMinButtonWidth(
        findIcon.implicitWidth,
        Math.ceil(smallLabelMetrics.advanceWidth(qsTr("Find"))))
    readonly property real _graphMinButtonWidth: root._labelMinButtonWidth(
        graphIcon.implicitWidth,
        Math.ceil(smallLabelMetrics.advanceWidth(qsTr("Graph"))))
    readonly property real _newNotebookMinButtonWidth: root._labelMinButtonWidth(
        newNotebookIcon.implicitWidth,
        Math.ceil(normalLabelMetrics.advanceWidth(qsTr("New Notebook"))))
    readonly property real _todayMinButtonWidth: root._labelMinButtonWidth(
        todayIcon.implicitWidth,
        Math.ceil(smallLabelMetrics.advanceWidth(qsTr("Today"))))
    readonly property real _sortMinButtonWidth: root._labelMinButtonWidth(
        sortIcon.implicitWidth,
        Math.ceil(normalLabelMetrics.advanceWidth(qsTr("Sort"))))
    readonly property real _findIconOnlyWidth: root._iconOnlyButtonWidth(findIcon.implicitWidth)
    readonly property real _todayIconOnlyWidth: root._iconOnlyButtonWidth(todayIcon.implicitWidth)
    // Graph and Sort share their half evenly, so they share one minimum.
    readonly property real _graphSortIconOnlyWidth: Math.max(
        root._iconOnlyButtonWidth(graphIcon.implicitWidth),
        root._iconOnlyButtonWidth(sortIcon.implicitWidth))
    readonly property real _topRowOthersIconOnlyWidth: ThemeManager.spacingSmall * 2 + root._findIconOnlyWidth
        + root._todayIconOnlyWidth
    readonly property real _bottomRowOthersIconOnlyWidth: ThemeManager.spacingSmall * 2
        + root._graphSortIconOnlyWidth * 2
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
                Layout.preferredWidth: root._primaryButtonWidth(
                    root._newPageMinButtonWidth, root.width, root._topRowOthersIconOnlyWidth)
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: newPageMouse.containsMouse || newPageMouse.pressed ? ThemeManager.surfaceHover : ThemeManager.surface
                border.width: 1
                border.color: ThemeManager.border
                opacity: root.canCreate ? 1.0 : 0.45

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    DocumentIcon {
                        id: newPageIcon
                        color: ThemeManager.text
                        pixelSize: ThemeManager.fontSizeNormal
                    }

                    Text {
                        id: newPageLabel
                        text: qsTr("New Page")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        visible: newPageButton.width >= root._newPageMinButtonWidth
                        onVisibleChanged: root._debugLogResizeState("newPageLabelVisibleChanged")
                    }
                }

                ToolTip.visible: newPageMouse.containsMouse
                ToolTip.text: qsTr("New page (%1)").arg("Ctrl+N") // i18n-ignore: shortcut

                Accessible.name: qsTr("New Page")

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
                id: todayButton
                objectName: "desktopTodayButton"
                Layout.fillWidth: true
                Layout.minimumWidth: root._todayIconOnlyWidth
                Layout.preferredHeight: root._buttonHeight
                radius: ThemeManager.radiusMedium
                color: todayMouse.containsMouse || todayMouse.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
                opacity: root.canCreate ? 1.0 : 0.45

                RowLayout {
                    anchors.centerIn: parent
                    spacing: ThemeManager.spacingSmall

                    Text {
                        id: todayIcon
                        text: "📅"
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }

                    Text {
                        id: todayLabel
                        text: qsTr("Today")
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                        visible: todayButton.width >= root._todayMinButtonWidth
                    }
                }

                ToolTip.visible: todayMouse.containsMouse
                ToolTip.text: qsTr("Today's journal page (%1)").arg(ShortcutPreferences.openTodayShortcut)

                Accessible.name: qsTr("Today")

                MouseArea {
                    id: todayMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    enabled: root.canCreate
                    onClicked: root.todayRequested()
                }
            }

            Rectangle {
                id: findButton
                objectName: "desktopFindButton"
                onWidthChanged: root._debugLogResizeState("findWidthChanged")
                Layout.fillWidth: true
                Layout.minimumWidth: root._findIconOnlyWidth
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
                        text: qsTr("Find")
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                        visible: findButton.width >= root._findMinButtonWidth
                        onVisibleChanged: root._debugLogResizeState("findLabelVisibleChanged")
                    }
                }

                ToolTip.visible: findMouse.containsMouse
                ToolTip.text: qsTr("Find (%1)").arg("Ctrl+F") // i18n-ignore: shortcut

                Accessible.name: qsTr("Find")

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
                Layout.preferredWidth: root._primaryButtonWidth(
                    root._newNotebookMinButtonWidth, root.width, root._bottomRowOthersIconOnlyWidth)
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
                        text: qsTr("New Notebook")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        visible: newNotebookButton.width >= root._newNotebookMinButtonWidth
                        onVisibleChanged: root._debugLogResizeState("newNotebookLabelVisibleChanged")
                    }
                }

                ToolTip.visible: newNotebookMouse.containsMouse
                ToolTip.text: qsTr("New notebook")

                Accessible.name: qsTr("New Notebook")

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
                Layout.minimumWidth: root._bottomRowOthersIconOnlyWidth - ThemeManager.spacingSmall
                Layout.preferredHeight: root._buttonHeight

                RowLayout {
                    anchors.fill: parent
                    spacing: ThemeManager.spacingSmall

                    Rectangle {
                        id: graphButton
                        objectName: "desktopGraphButton"
                        onWidthChanged: root._debugLogResizeState("graphWidthChanged")
                        Layout.fillWidth: true
                        Layout.minimumWidth: root._graphSortIconOnlyWidth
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
                                text: qsTr("Graph")
                                color: ThemeManager.textMuted
                                font.pixelSize: ThemeManager.fontSizeSmall
                                visible: graphButton.width >= root._graphMinButtonWidth
                                onVisibleChanged: root._debugLogResizeState("graphLabelVisibleChanged")
                            }
                        }

                        ToolTip.visible: graphMouse.containsMouse
                        ToolTip.text: qsTr("Page graph")

                        Accessible.name: qsTr("Page Graph")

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
                        Layout.minimumWidth: root._graphSortIconOnlyWidth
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
                                text: qsTr("Sort")
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                                visible: sortButton.width >= root._sortMinButtonWidth
                                onVisibleChanged: root._debugLogResizeState("sortLabelVisibleChanged")
                            }
                        }

                        Accessible.name: qsTr("Sort")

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
                }
            }
        }
    }
}
