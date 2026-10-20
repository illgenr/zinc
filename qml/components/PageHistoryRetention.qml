import QtQuick
import QtQuick.Controls
import zinc

Flow {
    id: root
    property string pageId: ""
    property bool globalDefault: false
    property int retentionDays: globalDefault ? DataStore.pageHistoryDefaultDays : DataStore.pageHistoryOverrideDays(pageId)
    spacing: ThemeManager.spacingSmall

    function refresh() {
        retentionDays = globalDefault ? DataStore.pageHistoryDefaultDays : DataStore.pageHistoryOverrideDays(pageId)
    }
    function save(days) {
        if (globalDefault) DataStore.pageHistoryDefaultDays = days
        else DataStore.setPageHistoryDays(pageId, days)
        refresh()
    }
    onPageIdChanged: refresh()
    Connections {
        target: DataStore
        function onPageHistoryDefaultDaysChanged() { root.refresh() }
        function onPageHistorySettingsChanged(pageId) { root.refresh() }
    }

    SettingsComboBox {
        id: mode
        objectName: "historyRetentionMode"
        width: Math.min(190, root.width)
        model: root.globalDefault ? [qsTr("Off"), qsTr("Keep for days")] : [qsTr("Use default"), qsTr("Off"), qsTr("Keep for days")]
        currentIndex: root.globalDefault ? (root.retentionDays > 0 ? 1 : 0)
                                        : (root.retentionDays < 0 ? 0 : root.retentionDays === 0 ? 1 : 2)
        onActivated: {
            const keep = root.globalDefault ? currentIndex === 1 : currentIndex === 2
            root.save(keep ? Math.max(1, parseInt(days.text, 10) || 30)
                           : root.globalDefault || currentIndex === 1 ? 0 : -1)
        }
    }
    TextField {
        id: days
        objectName: "historyRetentionDays"
        visible: root.retentionDays > 0
        width: Math.min(90, root.width)
        text: String(Math.max(1, root.retentionDays))
        validator: IntValidator { bottom: 1; top: 36500 }
        inputMethodHints: Qt.ImhDigitsOnly
        color: ThemeManager.text
        background: Rectangle {
            color: ThemeManager.surfaceHover
            border.color: days.activeFocus ? ThemeManager.accent : ThemeManager.border
            radius: ThemeManager.radiusSmall
        }
        onEditingFinished: {
            if (acceptableInput) root.save(parseInt(text, 10))
            else text = String(root.retentionDays)
        }
    }
    Text {
        visible: days.visible
        //: unit after the retention number field
        text: qsTr("days")
        height: mode.height
        verticalAlignment: Text.AlignVCenter
        color: ThemeManager.text
        font.pixelSize: ThemeManager.fontSizeSmall
    }
}
