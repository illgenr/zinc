import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Toolbar buttons that enabled extensions contribute ("contributes.toolbar" in manifest.json).
// Zinc draws every button itself: the label is the command's title (or the icon glyph, a short
// emoji or one of Zinc's fixed icon names), never an image or a path from the extension. Text
// is plain text. The owner reacts to commandRequested with the active editor's captured target.
// Hidden when no extension contributes a button, and on builds without extensions.
Rectangle {
    id: root
    objectName: "extensionToolbar"

    // The installed-extensions registry; tests inject their own.
    property var registry: ExtensionRegistry

    readonly property var items: registry.available ? registry.toolbarItems : []

    signal commandRequested(string packageId, string commandId)

    visible: items.length > 0
    implicitHeight: visible ? row.implicitHeight + ThemeManager.spacingTiny * 2 : 0
    color: ThemeManager.surface

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: ThemeManager.border
    }

    RowLayout {
        id: row
        anchors.left: parent.left
        anchors.leftMargin: ThemeManager.spacingMedium
        anchors.verticalCenter: parent.verticalCenter
        spacing: ThemeManager.spacingTiny

        Repeater {
            model: root.items
            delegate: ToolButton {
                required property var modelData
                objectName: "extensionToolbarButton"
                property string packageId: modelData.packageId
                property string commandId: modelData.commandId
                text: modelData.icon ? modelData.icon : modelData.title
                font.pixelSize: ThemeManager.fontSizeNormal
                palette.buttonText: ThemeManager.text
                palette.windowText: ThemeManager.text
                Accessible.name: modelData.title
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: modelData.tooltip ? modelData.tooltip : modelData.title
                onClicked: root.commandRequested(modelData.packageId, modelData.commandId)
            }
        }
    }
}
