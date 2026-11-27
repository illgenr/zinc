import QtQuick
import QtQuick.Controls
import zinc

// Toolbar button for Scheme REPL cells. Draws its own background and label from the theme so
// the platform style's light fill never shows in dark mode. "flat" buttons are transparent and
// tint with the accent blue on hover/press; "primary" (Run/Stop) is filled with the accent.
Button {
    id: root

    property string kind: "flat" // "flat" or "primary"
    property string suffix: ""

    // Pure: the colours for one interaction state, so every state can be checked in tests.
    function colorsFor(state) {
        const muted = ThemeManager.textMuted
        if (root.kind === "primary") {
            if (!state.enabled)
                return { fill: Qt.alpha(ThemeManager.accent, 0.35), label: Qt.rgba(1, 1, 1, 0.7),
                         border: "transparent" }
            return { fill: state.pressed || state.hovered ? ThemeManager.accentHover : ThemeManager.accent,
                     label: Qt.rgba(1, 1, 1, 1), border: "transparent" }
        }
        if (!state.enabled)
            return { fill: "transparent", label: muted, border: "transparent" }
        return {
            fill: state.pressed ? Qt.alpha(ThemeManager.accent, 0.30)
                : state.hovered ? Qt.alpha(ThemeManager.accent, 0.15) : "transparent",
            label: ThemeManager.text,
            border: state.pressed || state.hovered ? ThemeManager.accent : "transparent"
        }
    }

    readonly property var colors: colorsFor({ hovered: root.hovered, pressed: root.down,
                                              enabled: root.enabled })
    readonly property bool focusVisible: root.visualFocus

    hoverEnabled: true
    font.pixelSize: ThemeManager.fontSizeSmall
    topInset: 0
    bottomInset: 0
    leftInset: 0
    rightInset: 0
    verticalPadding: 2
    horizontalPadding: ThemeManager.spacingMedium

    background: Rectangle {
        implicitHeight: ThemeManager.controlLineHeight + 4
        radius: ThemeManager.radiusSmall
        color: root.colors.fill
        border.width: root.focusVisible ? 2 : 1
        border.color: root.focusVisible ? ThemeManager.accent : root.colors.border
    }

    contentItem: Text {
        text: root.text + root.suffix
        font: root.font
        color: root.colors.label
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
