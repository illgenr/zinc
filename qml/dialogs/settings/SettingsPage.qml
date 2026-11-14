import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import zinc

ScrollView {
    id: root
    default property alias pageContent: pageColumn.children

    clip: true
    // Content never scrolls sideways: a touch drag only moves the page up and down.
    contentWidth: availableWidth
    contentHeight: pageColumn.implicitHeight
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

    Component.onCompleted: {
        if (root.contentItem && "flickableDirection" in root.contentItem)
            root.contentItem.flickableDirection = Flickable.VerticalFlick
    }

    function scrollToRange(top, bottom) {
        const flickable = root.contentItem
        const viewportHeight = flickable.height
        let targetY = flickable.contentY
        if (top < targetY) targetY = top
        else if (bottom > targetY + viewportHeight) targetY = bottom - viewportHeight
        flickable.contentY = Math.max(0, Math.min(targetY, flickable.contentHeight - viewportHeight))
    }

    // Scrolls a search result into view and briefly outlines it.
    function revealItem(item) {
        if (!item) return
        // The page may have just become visible: lay out the layouts around the
        // item, outermost first, so its position is current.
        const chain = []
        for (let node = item.parent; node && node !== root; node = node.parent) chain.unshift(node)
        chain.forEach(node => node.ensurePolished())
        const flickable = root.contentItem
        const margin = ThemeManager.spacingSmall
        const pos = item.mapToItem(flickable.contentItem, 0, 0)
        const top = Math.max(0, pos.y - margin)
        const bottom = Math.min(top + item.height + margin * 2, top + flickable.height)
        scrollToRange(top, bottom)
        searchHighlight.x = Math.max(0, pos.x - margin)
        searchHighlight.y = top
        searchHighlight.width = Math.min(item.width + margin * 2, pageColumn.width + ThemeManager.spacingLarge)
        searchHighlight.height = item.height + margin * 2
        searchHighlightAnimation.restart()
    }

    function revealFocusedControl() {
        const window = root.Window.window
        const item = window ? window.activeFocusItem : null
        let ancestor = item
        while (ancestor && ancestor !== pageColumn) ancestor = ancestor.parent
        if (!ancestor || !root.visible) return

        const top = item.mapToItem(root.contentItem.contentItem, 0, 0).y
        scrollToRange(top, top + item.height)
    }

    Connections {
        target: root.Window.window
        function onActiveFocusItemChanged() { Qt.callLater(root.revealFocusedControl) }
    }

    ColumnLayout {
        id: pageColumn
        width: root.availableWidth - ThemeManager.spacingLarge
        spacing: ThemeManager.spacingLarge
    }

    Rectangle {
        id: searchHighlight
        objectName: "settingsSearchHighlight"
        z: 10
        opacity: 0
        visible: opacity > 0
        radius: ThemeManager.radiusSmall
        color: Qt.alpha(ThemeManager.accent, 0.12)
        border.width: 2
        border.color: ThemeManager.accent

        SequentialAnimation {
            id: searchHighlightAnimation
            PropertyAction { target: searchHighlight; property: "opacity"; value: 1 }
            PauseAnimation { duration: 1200 }
            NumberAnimation { target: searchHighlight; property: "opacity"; to: 0; duration: 600 }
        }
    }
}
