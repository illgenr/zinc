import QtQuick
import QtQuick.Controls
import "LinkInteraction.js" as LinkInteraction

// Delayed hover help for a link: tells the user how to edit it.
// parent must be the item that `point` coordinates are expressed in.
ToolTip {
    id: tip

    property string hoverKey: ""
    property point anchorPoint: Qt.point(0, 0)

    visible: false
    text: LinkInteraction.hoverText(Qt.platform.os)
    x: Math.max(0, Math.min((parent ? parent.width : 0) - implicitWidth, anchorPoint.x + 8))
    y: Math.max(0, Math.min((parent ? parent.height : 0) - implicitHeight, anchorPoint.y + 18))

    function track(key, point) {
        tip.anchorPoint = point
        if (key === tip.hoverKey) return
        tip.hoverKey = key
        tip.visible = false
        if (key !== "") showTimer.restart()
        else showTimer.stop()
    }

    function clear() {
        tip.hoverKey = ""
        tip.visible = false
        showTimer.stop()
    }

    Timer {
        id: showTimer
        interval: LinkInteraction.hoverDelayMs
        repeat: false
        onTriggered: tip.visible = tip.hoverKey !== ""
    }
}
