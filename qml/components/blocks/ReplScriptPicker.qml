import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Lists the scripts saved in the database (the Scripts notebook) with a text filter; choosing one
// emits chosen(pageId, name). Used by "Load Script..." and "Delete Script..." of a REPL cell.
// Scripts written for the cell's own language (preferredFence) come first, the rest follow.
ThemedDialog {
    id: root

    property var scripts: []
    property string preferredFence: ""
    property string filterText: ""
    // Maps a fence to the language label shown beside a script; set by the owner.
    property var labelForFence: function(fence) { return fence }

    signal chosen(string pageId, string name)

    readonly property var visibleScripts: {
        const needle = filterText.trim().toLowerCase()
        const matches = (scripts || []).filter(s => needle === "" || String(s.name).toLowerCase().indexOf(needle) >= 0)
        const preferred = s => s.fence === preferredFence ? 0 : 1
        return matches.slice().sort((a, b) => preferred(a) - preferred(b))
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(440, parent ? parent.width - 32 : 440)
    modal: true
    standardButtons: Dialog.Cancel
    onAboutToShow: filterText = ""
    onOpened: filterField.forceActiveFocus()

    background: Rectangle {
        color: ThemeManager.surface
        border.color: ThemeManager.border
        radius: ThemeManager.radiusMedium
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingSmall

        TextField {
            id: filterField
            objectName: "replScriptFilterField"
            Layout.fillWidth: true
            visible: (root.scripts || []).length > 0
            placeholderText: qsTr("Filter scripts")
            text: root.filterText
            onTextChanged: root.filterText = text
            color: ThemeManager.text
            placeholderTextColor: ThemeManager.textMuted
        }

        Label {
            objectName: "replScriptEmptyLabel"
            Layout.fillWidth: true
            visible: (root.scripts || []).length === 0
            enabled: false
            text: qsTr("No saved scripts")
            color: ThemeManager.textMuted
        }

        ListView {
            id: list
            objectName: "replScriptList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 260)
            visible: (root.scripts || []).length > 0
            clip: true
            model: root.visibleScripts
            delegate: ItemDelegate {
                id: row
                required property var modelData
                objectName: "replScriptRow"
                width: ListView.view.width
                highlighted: hovered
                contentItem: RowLayout {
                    Label {
                        Layout.fillWidth: true
                        text: row.modelData.name
                        elide: Text.ElideRight
                        color: ThemeManager.text
                    }
                    Label {
                        text: root.labelForFence(row.modelData.fence)
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }
                }
                background: Rectangle {
                    color: row.highlighted ? ThemeManager.surfaceHover : "transparent"
                    radius: ThemeManager.radiusSmall
                }
                onClicked: {
                    root.close()
                    root.chosen(row.modelData.pageId, row.modelData.name)
                }
            }
        }
    }
}
