import QtQuick
import QtQuick.Controls
import zinc

Menu {
    id: root
    property string pageId: ""
    property bool historyVisible: false
    property int overrideDays: DataStore.pageHistoryOverrideDays(pageId)
    signal toggleRequested()
    title: qsTr("Page history")
    enabled: pageId !== ""
    palette.window: ThemeManager.surface
    palette.base: ThemeManager.surface
    palette.text: ThemeManager.text
    palette.buttonText: ThemeManager.text
    palette.highlight: ThemeManager.accent
    palette.highlightedText: ThemeManager.text
    onPageIdChanged: overrideDays = DataStore.pageHistoryOverrideDays(pageId)
    Connections {
        target: DataStore
        function onPageHistorySettingsChanged(pageId) {
            root.overrideDays = DataStore.pageHistoryOverrideDays(root.pageId)
        }
    }
    MenuItem {
        objectName: "viewPageHistoryAction"
        text: qsTr("View page history")
        checkable: true
        checked: root.historyVisible
        onTriggered: root.toggleRequested()
    }
    MenuSeparator {}
    MenuItem {
        objectName: "pageHistoryInheritAction"
        text: qsTr("Retention: use default")
        checkable: true
        autoExclusive: true
        checked: root.overrideDays < 0
        onTriggered: DataStore.setPageHistoryDays(root.pageId, -1)
    }
    MenuItem {
        objectName: "pageHistoryOffAction"
        text: qsTr("Retention: off")
        checkable: true
        autoExclusive: true
        checked: root.overrideDays === 0
        onTriggered: DataStore.setPageHistoryDays(root.pageId, 0)
    }
    MenuItem {
        text: root.overrideDays > 0 ? qsTr("Retention: %Ln day(s)…", "", root.overrideDays) : qsTr("Retention: keep for days…")
        checkable: true
        autoExclusive: true
        checked: root.overrideDays > 0
        onTriggered: retentionDialog.open()
    }
    ThemedDialog {
        id: retentionDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(420, parent ? parent.width : 420)
        title: qsTr("Page history retention")
        modal: true
        standardButtons: Dialog.Close
        palette.window: ThemeManager.surface
        palette.text: ThemeManager.text
        palette.buttonText: ThemeManager.text
        contentItem: Column {
            spacing: ThemeManager.spacingMedium
            PageHistoryRetention { pageId: root.pageId; width: parent.width }
            Text {
                width: parent.width
                text: qsTr("Off stops recording. Existing revisions remain until their retention period expires.")
                wrapMode: Text.Wrap
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }
        }
    }
}
