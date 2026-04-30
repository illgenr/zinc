import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Popup {
    id: root

    property string currentIcon: "📄"
    signal iconSelected(string icon)

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: Math.min(320, parent ? parent.width - ThemeManager.spacingLarge * 2 : 320)
    height: Math.min(360, implicitHeight)
    padding: ThemeManager.spacingMedium

    readonly property var icons: [
        "📄", "📝", "📌", "⭐", "✅", "📅", "💡", "📚",
        "🔖", "📁", "🧭", "🎯", "⚙️", "🔒", "💬", "🧪",
        "🏠", "💼", "📈", "🧩", "🎨", "🎵", "🍳", "✈️"
    ]

    background: Rectangle {
        color: ThemeManager.surface
        radius: ThemeManager.radiusMedium
        border.width: 1
        border.color: ThemeManager.border
    }

    GridLayout {
        columns: 6
        anchors.fill: parent
        rowSpacing: ThemeManager.spacingSmall
        columnSpacing: ThemeManager.spacingSmall

        Repeater {
            model: root.icons

            delegate: Rectangle {
                Layout.preferredWidth: 40
                Layout.preferredHeight: 40
                radius: ThemeManager.radiusSmall
                color: iconMouse.containsMouse || modelData === root.currentIcon
                    ? ThemeManager.surfaceActive
                    : ThemeManager.surfaceHover
                border.width: modelData === root.currentIcon ? 1 : 0
                border.color: ThemeManager.accent

                Text {
                    anchors.centerIn: parent
                    text: modelData
                    font.pixelSize: 22
                }

                MouseArea {
                    id: iconMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.iconSelected(modelData)
                        root.close()
                    }
                }
            }
        }
    }
}
