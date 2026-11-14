import QtQuick
import QtQuick.Controls.Basic as Basic
import zinc

// A check box drawn from ThemeManager. The style's own label and box follow the
// dialog palette only in styles that read it (Fusion), so in a platform style or
// Material the label keeps the system's text color and size.
Basic.CheckBox {
    id: root

    // Set to elide a one-line label instead of wrapping it.
    property int elide: Text.ElideNone

    spacing: ThemeManager.spacingSmall
    font.pixelSize: ThemeManager.fontSizeNormal

    indicator: Rectangle {
        x: root.leftPadding
        y: root.topPadding + (root.availableHeight - height) / 2
        implicitWidth: 20
        implicitHeight: 20
        radius: ThemeManager.radiusSmall
        border.width: root.visualFocus ? 2 : 1
        border.color: root.checked || root.visualFocus || root.hovered ? ThemeManager.accent : ThemeManager.border
        color: root.checked ? ThemeManager.accent : ThemeManager.surfaceHover
        opacity: root.enabled ? 1.0 : 0.5

        Text {
            anchors.centerIn: parent
            text: "✓" // i18n-ignore: check mark
            visible: root.checked
            color: "#ffffff"
            font.pixelSize: ThemeManager.fontSizeSmall
        }
    }

    contentItem: Text {
        text: root.text
        color: root.enabled ? ThemeManager.text : ThemeManager.textMuted
        font.pixelSize: root.font.pixelSize
        wrapMode: root.elide === Text.ElideNone ? Text.Wrap : Text.NoWrap
        elide: root.elide
        verticalAlignment: Text.AlignVCenter
        leftPadding: root.indicator.width + root.spacing
    }
}
