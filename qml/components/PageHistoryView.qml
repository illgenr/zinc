import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "Placeholders.js" as Placeholders

Drawer {
    id: root
    property string pageId: ""
    property var versions: []
    property int selectedIndex: 0
    property bool showChanges: false
    readonly property var selectedVersion: versions[selectedIndex] || ({})
    property int retentionDays: DataStore.pageHistoryDays(pageId)
    parent: Overlay.overlay
    edge: Qt.RightEdge
    width: Math.min(1000, parent ? parent.width : 1000)
    height: parent ? parent.height : 650
    modal: false
    interactive: false
    padding: ThemeManager.spacingMedium
    background: Rectangle { color: ThemeManager.background; border.color: ThemeManager.border }
    palette.text: ThemeManager.text
    palette.buttonText: ThemeManager.text

    function refresh(resetSelection) {
        const group = resetSelection ? "" : selectedVersion.groupId
        const next = pageId && DataStore.isReady() ? DataStore.getPageHistory(pageId) : []
        const index = next.findIndex(version => version.groupId === group)
        versions = next
        selectedIndex = index < 0 ? 0 : index
        retentionDays = DataStore.pageHistoryDays(pageId)
    }
    function changes(version) {
        const before = (version.previousContent || "").split("\n")
        const after = (version.content || "").split("\n")
        let first = 0, tail = 0
        while (first < before.length && first < after.length && before[first] === after[first]) ++first
        while (tail < before.length - first && tail < after.length - first &&
               before[before.length - tail - 1] === after[after.length - tail - 1]) ++tail
        const result = []
        if (version.previousTitle !== version.title) {
            result.push({removed: true, oldLine: 0, newLine: 0, text: qsTr("Title: %1").arg(version.previousTitle)})
            result.push({removed: false, oldLine: 0, newLine: 0, text: qsTr("Title: %1").arg(version.title)})
        }
        return result.concat(before.slice(first, before.length - tail).map((line, index) => ({removed: true, oldLine: first + index + 1, newLine: 0, text: line})),
                             after.slice(first, after.length - tail).map((line, index) => ({removed: false, oldLine: 0, newLine: first + index + 1, text: line})))
    }
    onAboutToShow: {
        DataStore.capturePageHistory()
        refresh(true)
    }
    onPageIdChanged: {
        selectedIndex = 0
        if (!pageId) close()
        else if (visible) { DataStore.capturePageHistory(); refresh(true) }
    }
    Connections {
        target: DataStore
        function onPageHistoryChanged(pageId) { if (root.visible && pageId === root.pageId) root.refresh() }
        function onPageHistorySettingsChanged(pageId) { if (root.visible) root.refresh() }
        function onSchemaVersionChanged() { if (!DataStore.isReady()) { root.versions = []; root.close() } }
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingMedium
        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingMedium
            Text {
                text: qsTr("Page history")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeH2
            }
            SettingsButton { text: qsTr("Close"); onClicked: root.close() }
        }
        Text {
            Layout.fillWidth: true
            text: root.retentionDays > 0 ? qsTr("Recording every 30 seconds · Keeping %n day(s)", "", root.retentionDays)
                                        : qsTr("Recording is off. Retained revisions are available until they expire.")
            wrapMode: Text.Wrap
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
        }
        Text {
            Layout.fillWidth: true
            visible: root.versions.length === 0
            text: qsTr("No page history yet. Enable retention in the page menu or Settings → Data to record future changes.")
            wrapMode: Text.Wrap
            color: ThemeManager.textMuted
        }
        ScrollView {
            id: historyScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            visible: root.versions.length > 0
            contentWidth: availableWidth
            Flow {
                width: historyScroll.availableWidth
                spacing: ThemeManager.spacingMedium
                ListView {
                    width: Math.min(240, parent.width)
                    height: Math.max(180, root.availableHeight - 160)
                    clip: true
                    model: root.versions
                    spacing: ThemeManager.spacingSmall
                    delegate: ItemDelegate {
                        required property int index
                        required property var modelData
                        width: ListView.view.width
                        height: label.implicitHeight + ThemeManager.spacingMedium * 2
                        background: Rectangle {
                            radius: ThemeManager.radiusSmall
                            color: index === root.selectedIndex ? ThemeManager.accentLight : ThemeManager.surface
                            border.color: ThemeManager.border
                        }
                        contentItem: Text {
                            id: label
                            text: modelData.changeCount === 0 ? qsTr("Initial version") :
                                Qt.formatDateTime(new Date(Number(modelData.recordedAt)), "MMM d, yyyy hh:mm:ss") +
                                "\n" + qsTr("%n grouped change(s)", "", modelData.changeCount)
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }
                        onClicked: root.selectedIndex = index
                    }
                }
                Column {
                    width: parent.width < 560 ? parent.width : parent.width - 240 - parent.spacing
                    spacing: ThemeManager.spacingSmall
                    Text {
                        width: parent.width
                        text: Placeholders.pageTitle(root.selectedVersion.title)
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeH2
                        wrapMode: Text.Wrap
                    }
                    Flow {
                        width: parent.width
                        spacing: ThemeManager.spacingSmall
                        SettingsButton { text: qsTr("Version"); onClicked: root.showChanges = false }
                        SettingsButton { text: qsTr("Changes"); onClicked: root.showChanges = true }
                    }
                    ScrollView {
                        id: previewScroll
                        width: parent.width
                        height: Math.max(180, root.availableHeight - 230)
                        clip: true
                        Item {
                            width: previewScroll.availableWidth
                            height: root.showChanges ? changeColumn.implicitHeight : versionText.implicitHeight
                            TextArea {
                                id: versionText
                                objectName: "historyVersionText"
                                visible: !root.showChanges
                                width: parent.width
                                text: root.selectedVersion.content || ""
                                textFormat: TextEdit.PlainText
                                readOnly: true
                                selectByMouse: true
                                wrapMode: TextEdit.Wrap
                                color: ThemeManager.text
                                selectionColor: ThemeManager.accent
                                selectedTextColor: ThemeManager.text
                                background: Rectangle { color: ThemeManager.surface }
                            }
                            Column {
                                id: changeColumn
                                visible: root.showChanges
                                width: parent.width
                                Row {
                                    spacing: ThemeManager.spacingSmall
                                    Text {
                                        width: 42
                                        //: Column header for the previous version in the page history diff
                                        text: qsTr("Old")
                                        horizontalAlignment: Text.AlignRight
                                        color: ThemeManager.textMuted
                                        font.pixelSize: ThemeManager.fontSizeSmall
                                    }
                                    Text {
                                        width: 42
                                        //: Column header for the newer version in the page history diff
                                        text: qsTr("New")
                                        horizontalAlignment: Text.AlignRight
                                        color: ThemeManager.textMuted
                                        font.pixelSize: ThemeManager.fontSizeSmall
                                    }
                                }
                                Repeater {
                                    model: root.changes(root.selectedVersion)
                                    Row {
                                        required property var modelData
                                        width: parent.width
                                        spacing: ThemeManager.spacingSmall
                                        Text {
                                            objectName: "historyOldLineNumber"
                                            width: 42
                                            text: modelData.oldLine || ""
                                            horizontalAlignment: Text.AlignRight
                                            color: ThemeManager.textMuted
                                            font.family: ThemeManager.monoFontFamily
                                            font.pixelSize: ThemeManager.fontSizeNormal
                                        }
                                        Text {
                                            objectName: "historyNewLineNumber"
                                            width: 42
                                            text: modelData.newLine || ""
                                            horizontalAlignment: Text.AlignRight
                                            color: ThemeManager.textMuted
                                            font.family: ThemeManager.monoFontFamily
                                            font.pixelSize: ThemeManager.fontSizeNormal
                                        }
                                        TextEdit {
                                            width: Math.max(1, parent.width - 84 - parent.spacing * 2)
                                            text: (modelData.removed ? "− " : "+ ") + modelData.text
                                            color: modelData.removed ? ThemeManager.danger : ThemeManager.success
                                            textFormat: TextEdit.PlainText
                                            readOnly: true
                                            selectByMouse: true
                                            wrapMode: TextEdit.Wrap
                                            font.pixelSize: ThemeManager.fontSizeNormal
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
