import QtQuick
import QtQuick.Controls
import zinc

ComboBox {
    id: root
    readonly property bool focusVisible: root.visualFocus || root.activeFocus

    background: Rectangle {
        implicitHeight: 32
        radius: ThemeManager.radiusSmall
        color: root.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
        border.width: root.focusVisible ? 2 : 1
        border.color: root.focusVisible ? ThemeManager.accent : ThemeManager.border
    }

    contentItem: Text {
        leftPadding: 8
        rightPadding: 18
        text: root.displayText
        font.pixelSize: ThemeManager.fontSizeSmall
        color: ThemeManager.text
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    indicator: Text {
        text: "▼"
        color: ThemeManager.textMuted
        font.pixelSize: 10
        anchors.right: parent.right
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
    }

    // The style's own list follows the system appearance (white on iOS) while the rows
    // use the theme's text color, so both are drawn from ThemeManager here.
    delegate: ItemDelegate {
        id: row
        required property var model
        required property int index
        width: ListView.view ? ListView.view.width : implicitWidth
        text: model[root.textRole]
        highlighted: root.highlightedIndex === index
        hoverEnabled: root.hoverEnabled
        contentItem: Text {
            text: row.text
            font.pixelSize: ThemeManager.fontSizeSmall
            font.weight: root.currentIndex === row.index ? Font.DemiBold : Font.Normal
            color: ThemeManager.text
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            color: row.highlighted || row.pressed || row.hovered ? ThemeManager.surfaceActive : "transparent"
        }
    }

    popup: Popup {
        y: root.height
        width: root.width
        implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
        padding: 1

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: root.popup.visible ? root.delegateModel : null
            currentIndex: root.highlightedIndex
            ScrollIndicator.vertical: ScrollIndicator {}
        }

        background: Rectangle {
            color: ThemeManager.surface
            radius: ThemeManager.radiusSmall
            border.width: 1
            border.color: ThemeManager.border
        }
    }
}
