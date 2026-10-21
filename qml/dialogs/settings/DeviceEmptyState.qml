import QtQuick
import QtQuick.Layouts
import zinc

// Placeholder card for an empty device list.
Rectangle {
    id: root

    property string text: ""
    property string hint: ""

    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + ThemeManager.spacingLarge * 2
    radius: ThemeManager.radiusLarge
    color: "transparent"
    border.width: 1
    border.color: ThemeManager.border

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.margins: ThemeManager.spacingLarge
        spacing: ThemeManager.spacingTiny

        Text {
            Layout.fillWidth: true
            text: root.text
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: root.hint !== ""
            text: root.hint
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }
    }
}
