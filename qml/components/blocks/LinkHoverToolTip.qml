import QtQuick
import zinc
import QtQuick.Controls
import "LinkInteraction.js" as LinkInteraction

// Delayed hover help for a link: tells the user how to edit it.
// Only the delay timer exists until a link is first hovered; the ToolTip is created then and reused.
// host must be the item that `point` coordinates are expressed in.
Timer {
    id: tip

    property Item host: null
    property string hoverKey: ""
    property point anchorPoint: Qt.point(0, 0)
    property ToolTip popup: null
    readonly property bool visible: !!tip.popup && tip.popup.visible
    readonly property string text: LinkInteraction.hoverText(PlatformInfo.os)

    interval: LinkInteraction.hoverDelayMs
    repeat: false
    onTriggered: if (tip.hoverKey !== "") tip.show()

    function show() {
        if (!tip.popup && tip.host) tip.popup = popupComponent.createObject(tip.host)
        if (tip.popup) tip.popup.visible = true
    }

    function hide() {
        if (tip.popup) tip.popup.visible = false
    }

    function track(key, point) {
        tip.anchorPoint = point
        if (key === tip.hoverKey) return
        tip.hoverKey = key
        tip.hide()
        if (key !== "") tip.restart()
        else tip.stop()
    }

    function clear() {
        tip.hoverKey = ""
        tip.hide()
        tip.stop()
    }

    property Component popupComponent: Component {
        ToolTip {
            visible: false
            text: tip.text
            x: Math.max(0, Math.min((parent ? parent.width : 0) - implicitWidth, tip.anchorPoint.x + 8))
            y: Math.max(0, Math.min((parent ? parent.height : 0) - implicitHeight, tip.anchorPoint.y + 18))
        }
    }
}
