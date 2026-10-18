import QtQuick
import zinc

// Small spinner with a caption, shown in place of page content that is still on its way.
// Fades in after `revealDelayMs` so loads that finish quickly never flash it.
Item {
    id: root

    property bool active: false
    property string text: ""
    property int revealDelayMs: 400
    property bool revealed: false

    implicitWidth: Math.max(spinner.width, caption.implicitWidth)
    implicitHeight: spinner.height + ThemeManager.spacingMedium + caption.implicitHeight
    opacity: revealed ? 1 : 0
    visible: opacity > 0

    Behavior on opacity { NumberAnimation { duration: ThemeManager.animationSlow; easing.type: Easing.OutCubic } }

    onActiveChanged: {
        if (active) {
            revealTimer.restart()
        } else {
            revealTimer.stop()
            revealed = false
        }
    }
    Component.onCompleted: if (active) revealTimer.restart()

    Timer {
        id: revealTimer
        interval: root.revealDelayMs
        onTriggered: root.revealed = root.active
    }

    Canvas {
        id: spinner
        width: 22
        height: 22
        anchors.horizontalCenter: parent.horizontalCenter
        readonly property color trackColor: ThemeManager.textMuted
        readonly property color arcColor: ThemeManager.textSecondary
        onTrackColorChanged: requestPaint()
        onArcColorChanged: requestPaint()

        onPaint: {
            const ctx = getContext("2d")
            const lineWidth = 2
            const radius = (width - lineWidth) / 2
            ctx.reset()
            ctx.lineWidth = lineWidth
            ctx.lineCap = "round"
            ctx.globalAlpha = 0.35
            ctx.strokeStyle = trackColor
            ctx.beginPath()
            ctx.arc(width / 2, height / 2, radius, 0, Math.PI * 2)
            ctx.stroke()
            ctx.globalAlpha = 1
            ctx.strokeStyle = arcColor
            ctx.beginPath()
            ctx.arc(width / 2, height / 2, radius, -Math.PI / 2, Math.PI / 4)
            ctx.stroke()
        }

        RotationAnimator on rotation {
            from: 0
            to: 360
            duration: 1000
            loops: Animation.Infinite
            running: root.visible
        }
    }

    Text {
        id: caption
        anchors.top: spinner.bottom
        anchors.topMargin: ThemeManager.spacingMedium
        anchors.horizontalCenter: parent.horizontalCenter
        visible: text !== ""
        text: root.text
        color: ThemeManager.textMuted
        font.pixelSize: ThemeManager.fontSizeSmall
    }
}
