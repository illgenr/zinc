import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import zinc

ScrollView {
    id: root
    default property alias pageContent: pageColumn.children

    clip: true
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

    function revealFocusedControl() {
        const window = root.Window.window
        const item = window ? window.activeFocusItem : null
        let ancestor = item
        while (ancestor && ancestor !== pageColumn) ancestor = ancestor.parent
        if (!ancestor || !root.visible) return

        const flickable = root.contentItem
        const top = item.mapToItem(flickable.contentItem, 0, 0).y
        const bottom = top + item.height
        const viewportHeight = flickable.height
        let targetY = flickable.contentY
        if (top < targetY) targetY = top
        else if (bottom > targetY + viewportHeight) targetY = bottom - viewportHeight
        flickable.contentY = Math.max(0, Math.min(targetY, flickable.contentHeight - viewportHeight))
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
}
