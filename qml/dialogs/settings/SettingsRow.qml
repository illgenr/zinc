import QtQuick
import QtQuick.Layouts
import zinc

// A labelled setting. The control sits right of the label when both fit on one
// line; otherwise it moves under the label and spans the row.
GridLayout {
    id: root
    property string label: ""
    property real controlWidth: 110
    // False hides the row and leaves it out of settings search.
    property bool available: true
    readonly property string searchKind: "row"
    readonly property string searchLabel: label
    readonly property bool stacked: width > 0
        && labelText.implicitWidth + columnSpacing + controlWidth > width
    default property alias control: rowControl.children

    Layout.fillWidth: true
    visible: available
    columns: stacked ? 1 : 2
    columnSpacing: ThemeManager.spacingSmall
    rowSpacing: ThemeManager.spacingSmall / 2

    Text {
        id: labelText
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        text: root.label
        color: ThemeManager.textSecondary
        font.pixelSize: ThemeManager.fontSizeNormal
        wrapMode: Text.Wrap
    }

    Item {
        id: rowControl
        Layout.fillWidth: root.stacked
        Layout.preferredWidth: root.controlWidth
        Layout.preferredHeight: Math.max(32, childrenRect.height)
    }
}
