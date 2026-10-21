import QtQuick
import QtQuick.Controls
import zinc

// Compact action for a device card. Sized by its label (never a fixed width), so translated
// labels are not clipped; cards stretch it to fill the row on narrow screens.
Button {
    id: root

    property string kind: "secondary" // "primary", "secondary" or "danger"
    property bool touchSized: false

    readonly property bool focusVisible: root.visualFocus || root.activeFocus
    readonly property color fillColor: {
        if (root.kind === "primary" && root.enabled)
            return root.pressed ? ThemeManager.accentHover : ThemeManager.accent
        if (root.pressed) return ThemeManager.surfaceActive
        return root.hovered ? ThemeManager.surfaceHover : ThemeManager.background
    }
    readonly property color labelColor: {
        if (!root.enabled) return ThemeManager.textMuted
        if (root.kind === "primary") return "white"
        if (root.kind === "danger") return ThemeManager.danger
        return ThemeManager.text
    }

    implicitHeight: root.touchSized ? ThemeManager.mobileControlHeight : ThemeManager.controlLineHeight + 12
    implicitWidth: Math.max(implicitHeight * 2, label.implicitWidth + ThemeManager.spacingLarge * 2)
    hoverEnabled: true
    opacity: root.enabled ? 1 : 0.55

    background: Rectangle {
        radius: height / 2
        color: root.fillColor
        border.width: root.focusVisible ? 2 : (root.kind === "primary" ? 0 : 1)
        border.color: root.focusVisible ? ThemeManager.accent
                     : root.kind === "danger" ? Qt.alpha(ThemeManager.danger, 0.45)
                     : ThemeManager.border

        Behavior on color { ColorAnimation { duration: ThemeManager.animationFast } }
    }

    contentItem: Text {
        id: label
        text: root.text
        color: root.labelColor
        font.pixelSize: ThemeManager.fontSizeSmall
        font.weight: Font.Medium
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
