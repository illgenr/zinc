import QtQuick
import QtQuick.Controls.Basic
import zinc

// A compact two-digit field for hours or minutes. The field, text and +/− buttons are drawn
// from ThemeManager: the style's own SpinBox is wide (it pushed the date picker off a phone
// screen) and draws dark text on a grey field in dark mode on Android.
SpinBox {
    id: root
    editable: true
    font.pixelSize: ThemeManager.fontSizeNormal
    readonly property int buttonWidth: 30

    implicitWidth: 2 * buttonWidth + 36
    implicitHeight: 34
    leftPadding: buttonWidth
    rightPadding: buttonWidth
    topPadding: 0
    bottomPadding: 0

    textFromValue: function(value) { return value < 10 ? "0" + value : String(value) }
    valueFromText: function(text) {
        const parsed = parseInt(text, 10)
        return isNaN(parsed) ? root.value : Math.max(root.from, Math.min(root.to, parsed))
    }

    contentItem: TextInput {
        text: root.displayText
        font: root.font
        color: ThemeManager.text
        selectionColor: ThemeManager.accent
        selectedTextColor: "#ffffff"
        horizontalAlignment: Qt.AlignHCenter
        verticalAlignment: Qt.AlignVCenter
        readOnly: !root.editable
        validator: root.validator
        inputMethodHints: Qt.ImhDigitsOnly
        selectByMouse: true
    }

    up.indicator: Rectangle {
        x: root.mirrored ? 0 : root.width - width
        width: root.buttonWidth
        height: root.height
        radius: ThemeManager.radiusSmall
        color: root.up.pressed ? ThemeManager.surfaceActive : "transparent"
        Text {
            anchors.centerIn: parent
            text: "+"
            color: root.value < root.to ? ThemeManager.text : ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeLarge
        }
    }

    down.indicator: Rectangle {
        x: root.mirrored ? root.width - width : 0
        width: root.buttonWidth
        height: root.height
        radius: ThemeManager.radiusSmall
        color: root.down.pressed ? ThemeManager.surfaceActive : "transparent"
        Text {
            anchors.centerIn: parent
            text: "−" // i18n-ignore: minus sign
            color: root.value > root.from ? ThemeManager.text : ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeLarge
        }
    }

    background: Rectangle {
        implicitWidth: root.implicitWidth
        implicitHeight: root.implicitHeight
        radius: ThemeManager.radiusSmall
        color: ThemeManager.surfaceHover
        border.width: root.activeFocus ? 2 : 1
        border.color: root.activeFocus ? ThemeManager.accent : ThemeManager.border
    }
}
