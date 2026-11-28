import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Status bar items that enabled extensions contribute ("contributes.statusBar"). The text is the
// latest setStatus text of this session, else the manifest's initial text, always drawn as plain
// text. An item with a command is a flat button that runs it (commandRequested). Hidden when no
// item exists.
Rectangle {
    id: root
    objectName: "extensionStatusBar"

    property var registry: ExtensionRegistry

    readonly property var items: registry.available ? registry.statusItems : []

    signal commandRequested(string packageId, string commandId)

    visible: items.length > 0
    implicitHeight: visible ? row.implicitHeight + ThemeManager.spacingTiny * 2 : 0
    color: ThemeManager.surface

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: ThemeManager.border
    }

    RowLayout {
        id: row
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: ThemeManager.spacingMedium
        anchors.rightMargin: ThemeManager.spacingMedium
        anchors.verticalCenter: parent.verticalCenter
        spacing: ThemeManager.spacingMedium

        Repeater {
            model: root.items
            delegate: Item {
                id: entry
                required property var modelData
                objectName: "extensionStatusItem"
                property string packageId: modelData.packageId
                property string itemId: modelData.itemId
                property string itemText: modelData.text
                property string commandId: modelData.commandId
                implicitWidth: label.implicitWidth + ThemeManager.spacingSmall * 2
                implicitHeight: label.implicitHeight + ThemeManager.spacingTiny

                Rectangle {
                    anchors.fill: parent
                    radius: ThemeManager.radiusSmall
                    color: area.containsMouse && entry.commandId !== "" ? ThemeManager.surfaceHover : "transparent"
                }
                Text {
                    id: label
                    anchors.centerIn: parent
                    text: entry.itemText
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeSmall
                }
                MouseArea {
                    id: area
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: entry.commandId !== ""
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: root.commandRequested(entry.packageId, entry.commandId)
                }
            }
        }
        Item { Layout.fillWidth: true }
    }
}
