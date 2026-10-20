import QtQuick
import QtQuick.Controls
import zinc

Item {
    id: root
    default property alias tabs: tabContent.data
    required property Item tabRow
    property string activeTabId: ""
    readonly property real maximumTabWidth: Math.max(0, width - leftButton.width - rightButton.width)
    readonly property bool overflowing: tabRow.width > width

    function scrollBy(distance) {
        viewport.contentX = Math.max(0, Math.min(viewport.contentWidth - viewport.width,
                                                viewport.contentX + distance))
    }

    function revealActiveTab() {
        for (const tab of tabRow.children) {
            if (tab.tabId === undefined || tab.tabId !== activeTabId || tab.width <= 0) continue
            if (tab.x < viewport.contentX) viewport.contentX = tab.x
            else if (tab.x + tab.width > viewport.contentX + viewport.width)
                viewport.contentX = tab.x + tab.width - viewport.width
            scrollBy(0)
            return
        }
        scrollBy(0)
    }

    onActiveTabIdChanged: Qt.callLater(revealActiveTab)
    onVisibleChanged: Qt.callLater(revealActiveTab)
    Component.onCompleted: Qt.callLater(revealActiveTab)

    ToolButton {
        id: leftButton
        objectName: "scrollTabsLeft"
        width: 24
        height: parent.height
        visible: root.overflowing
        enabled: viewport.contentX > 0
        text: "‹"
        Accessible.name: qsTr("Scroll tabs left")
        contentItem: Text {
            text: parent.text
            color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            color: parent.hovered ? ThemeManager.surfaceHover : "transparent"
        }
        onClicked: root.scrollBy(-viewport.width / 2)
        ToolTip.visible: hovered
        ToolTip.text: Accessible.name
    }

    Flickable {
        id: viewport
        objectName: "tabViewport"
        x: root.overflowing ? leftButton.width : 0
        width: Math.max(0, root.width - (root.overflowing ? leftButton.width + rightButton.width : 0))
        height: parent.height
        contentWidth: root.tabRow.width
        contentHeight: height
        clip: true
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        onWidthChanged: Qt.callLater(root.revealActiveTab)
        onContentWidthChanged: Qt.callLater(root.revealActiveTab)

        Item {
            id: tabContent
            width: viewport.contentWidth
            height: viewport.height
        }
    }

    ToolButton {
        id: rightButton
        objectName: "scrollTabsRight"
        anchors.right: parent.right
        width: 24
        height: parent.height
        visible: root.overflowing
        enabled: viewport.contentX + viewport.width < viewport.contentWidth
        text: "›"
        Accessible.name: qsTr("Scroll tabs right")
        contentItem: Text {
            text: parent.text
            color: parent.enabled ? ThemeManager.text : ThemeManager.textMuted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            color: parent.hovered ? ThemeManager.surfaceHover : "transparent"
        }
        onClicked: root.scrollBy(viewport.width / 2)
        ToolTip.visible: hovered
        ToolTip.text: Accessible.name
    }
}
