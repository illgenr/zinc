import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import zinc
import "PageIconCatalog.js" as Catalog

Popup {
    id: root

    property string currentIcon: Catalog.defaultIcon
    property string selectedCategory: "essentials"
    property string searchText: ""
    property var recents: []
    property string hoveredIcon: ""
    signal iconSelected(string icon)

    readonly property int recentLimit: 24
    readonly property int cellSize: 40
    readonly property bool searching: searchText.trim() !== ""
    readonly property var tabs: (recents.length > 0
            ? [{ id: "recent", name: qsTr("Recent"), glyph: "🕘" }]
            : []).concat(Catalog.categories.map(c => ({ id: c.id, name: Catalog.displayName(c.name), glyph: c.glyph })))
    readonly property var visibleIcons: searching
        ? Catalog.search(searchText)
        : selectedCategory === "recent"
            ? recents.map(icon => ({ icon: icon, name: Catalog.iconName(icon), keywords: "" }))
            : Catalog.categoryById(selectedCategory).icons
    readonly property string sectionTitle: searching
        ? (visibleIcons.length > 0 ? qsTr("Results") : "")
        : (tabs.find(t => t.id === selectedCategory) || tabs[0]).name
    readonly property string previewIcon: hoveredIcon !== "" ? hoveredIcon : currentIcon

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"

    Loader {
        id: settingsLoader
        active: root.settingsEnabled
        sourceComponent: Settings {
            category: "pageIconPicker"
            property string recentsJson: "[]"
        }
        onLoaded: root.recents = Catalog.parseRecents(item.recentsJson)
    }

    function choose(icon) {
        if (!icon) return
        recents = Catalog.withRecent(recents, icon, recentLimit)
        if (settingsLoader.item) settingsLoader.item.recentsJson = JSON.stringify(recents)
        iconSelected(icon)
        close()
    }

    // Opens below the anchor (or above when there is no room), clamped inside the parent.
    function openNear(anchor) {
        const host = parent
        if (anchor && host) {
            const margin = ThemeManager.spacingSmall
            const below = anchor.mapToItem(host, 0, anchor.height + ThemeManager.spacingTiny)
            const above = anchor.mapToItem(host, 0, -ThemeManager.spacingTiny)
            const fitsBelow = below.y + height <= host.height - margin
            x = Math.max(margin, Math.min(below.x, host.width - width - margin))
            y = Math.max(margin, fitsBelow ? below.y : Math.min(above.y - height, host.height - height - margin))
        }
        open()
    }

    modal: false
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: Math.min(372, parent ? parent.width - ThemeManager.spacingLarge * 2 : 372)
    height: Math.min(408, parent ? parent.height - ThemeManager.spacingLarge * 2 : 408)
    padding: ThemeManager.spacingMedium

    onOpened: {
        searchText = ""
        hoveredIcon = ""
        selectedCategory = recents.length > 0 ? "recent" : "essentials"
        grid.positionViewAtBeginning()
        searchField.forceActiveFocus()
    }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: ThemeManager.animationFast }
        NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: ThemeManager.animationNormal; easing.type: Easing.OutCubic }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: ThemeManager.animationFast }
    }

    background: Item {
        // Soft layered shadow without requiring an effects module.
        Repeater {
            model: 3
            Rectangle {
                anchors.fill: parent
                anchors.margins: -(index + 1) * 2
                anchors.topMargin: -(index + 1) * 1
                anchors.bottomMargin: -(index + 1) * 3
                radius: ThemeManager.radiusLarge * 1.5 + (index + 1) * 2
                color: "transparent"
                border.width: 2
                border.color: Qt.rgba(0, 0, 0, ThemeManager.isDark ? 0.18 - index * 0.05 : 0.06 - index * 0.018)
            }
        }
        Rectangle {
            anchors.fill: parent
            radius: ThemeManager.radiusLarge * 1.5
            color: ThemeManager.isDark ? ThemeManager.surface : ThemeManager.background
            border.width: 1
            border.color: ThemeManager.border
        }
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingSmall

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            TextField {
                id: searchField
                objectName: "pageIconSearchField"
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                placeholderText: qsTr("Search icons…")
                placeholderTextColor: ThemeManager.textPlaceholder
                text: root.searchText
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                leftPadding: 30
                rightPadding: ThemeManager.spacingSmall
                verticalAlignment: TextInput.AlignVCenter
                onTextChanged: if (root.searchText !== text) root.searchText = text
                Keys.onReturnPressed: if (root.visibleIcons.length > 0) root.choose(root.visibleIcons[0].icon)
                Keys.onEnterPressed: if (root.visibleIcons.length > 0) root.choose(root.visibleIcons[0].icon)

                background: Rectangle {
                    radius: ThemeManager.radiusLarge
                    color: ThemeManager.surfaceHover
                    border.width: searchField.activeFocus ? 1.5 : 0
                    border.color: ThemeManager.accent

                    // Magnifier glyph drawn from primitives so it themes with the text color.
                    Item {
                        x: 10
                        anchors.verticalCenter: parent.verticalCenter
                        width: 14
                        height: 14
                        opacity: 0.7
                        Rectangle {
                            width: 10
                            height: 10
                            radius: 5
                            color: "transparent"
                            border.width: 1.5
                            border.color: ThemeManager.textSecondary
                        }
                        Rectangle {
                            x: 8.5
                            y: 9.5
                            width: 5
                            height: 1.5
                            radius: 1
                            rotation: 45
                            color: ThemeManager.textSecondary
                        }
                    }
                }
            }

            AbstractButton {
                id: resetButton
                objectName: "pageIconResetButton"
                visible: root.currentIcon !== Catalog.defaultIcon
                Layout.preferredHeight: 34
                padding: ThemeManager.spacingSmall
                hoverEnabled: true
                onClicked: root.choose(Catalog.defaultIcon)
                contentItem: Text {
                    text: qsTr("Reset")
                    color: resetButton.hovered ? ThemeManager.text : ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeSmall
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: ThemeManager.radiusLarge
                    color: resetButton.hovered ? ThemeManager.surfaceHover : "transparent"
                }
            }
        }

        // Category tabs
        ListView {
            id: tabStrip
            objectName: "pageIconCategoryTabs"
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            orientation: ListView.Horizontal
            spacing: 2
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: root.tabs

            delegate: AbstractButton {
                id: tabButton
                required property var modelData
                readonly property bool active: !root.searching && root.selectedCategory === modelData.id
                width: 34
                height: 34
                hoverEnabled: true
                onClicked: {
                    root.selectedCategory = modelData.id
                    root.searchText = ""
                    grid.positionViewAtBeginning()
                }

                ToolTip.visible: hovered
                ToolTip.delay: 400
                ToolTip.text: modelData.name

                contentItem: Text {
                    text: tabButton.modelData.glyph
                    font.pixelSize: 18
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    opacity: tabButton.active || tabButton.hovered ? 1 : 0.55
                    Behavior on opacity { NumberAnimation { duration: ThemeManager.animationFast } }
                }
                background: Rectangle {
                    radius: ThemeManager.radiusLarge
                    color: tabButton.active ? ThemeManager.accentLight
                        : tabButton.hovered ? ThemeManager.surfaceHover : "transparent"
                    Rectangle {
                        visible: tabButton.active
                        anchors.bottom: parent.bottom
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: 14
                        height: 2
                        radius: 1
                        color: ThemeManager.accent
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: ThemeManager.spacingTiny
            leftPadding: 2
            visible: text !== ""
            text: root.sectionTitle.toUpperCase()
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall - 1
            font.weight: Font.DemiBold
            font.letterSpacing: 0.6
        }

        GridView {
            id: grid
            objectName: "pageIconGrid"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            readonly property int columns: Math.max(4, Math.floor(width / root.cellSize))
            cellWidth: Math.floor(width / columns)
            cellHeight: root.cellSize
            model: root.visibleIcons
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: Item {
                id: cell
                required property var modelData
                readonly property bool selected: modelData.icon === root.currentIcon
                width: grid.cellWidth
                height: grid.cellHeight

                Rectangle {
                    anchors.centerIn: parent
                    width: root.cellSize - 4
                    height: root.cellSize - 4
                    radius: ThemeManager.radiusLarge
                    color: cell.selected ? ThemeManager.accentLight
                        : iconMouse.containsMouse ? ThemeManager.surfaceHover : "transparent"
                    border.width: cell.selected ? 1.5 : 0
                    border.color: ThemeManager.accent

                    Text {
                        anchors.centerIn: parent
                        text: cell.modelData.icon
                        font.pixelSize: 24
                        scale: iconMouse.pressed ? 0.9 : iconMouse.containsMouse ? 1.12 : 1
                        Behavior on scale { NumberAnimation { duration: ThemeManager.animationFast; easing.type: Easing.OutCubic } }
                    }
                }

                MouseArea {
                    id: iconMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onContainsMouseChanged: {
                        if (containsMouse) root.hoveredIcon = cell.modelData.icon
                        else if (root.hoveredIcon === cell.modelData.icon) root.hoveredIcon = ""
                    }
                    onClicked: root.choose(cell.modelData.icon)
                }
            }

            Text {
                anchors.centerIn: parent
                visible: grid.count === 0
                text: root.searching ? qsTr("No icons match “%1”").arg(root.searchText.trim()) : qsTr("Nothing here yet")
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeNormal
            }
        }

        // Preview footer
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: ThemeManager.borderLight
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Rectangle {
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                radius: ThemeManager.radiusLarge
                color: ThemeManager.surfaceHover
                Text {
                    anchors.centerIn: parent
                    text: root.previewIcon
                    font.pixelSize: 20
                }
            }

            Text {
                Layout.fillWidth: true
                text: Catalog.iconName(root.previewIcon) || qsTr("Custom icon")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                font.weight: Font.Medium
                elide: Text.ElideRight
            }

            Text {
                text: root.hoveredIcon !== "" ? qsTr("Click to apply") : qsTr("Current")
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }
        }
    }
}
