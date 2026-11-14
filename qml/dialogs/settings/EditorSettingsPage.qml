import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    function focusFirstControl() {
        if (!gutterPositionField || !gutterPositionField.visible || !gutterPositionField.enabled) {
            console.log("EditorSettingsPage focus: gutterPositionField unavailable visible=",
                        gutterPositionField ? gutterPositionField.visible : "n/a",
                        "enabled=", gutterPositionField ? gutterPositionField.enabled : "n/a")
            return false
        }
        console.log("EditorSettingsPage focus: focusing gutterPositionField")
        gutterPositionField.forceActiveFocus()
        return true
    }

    SettingsSection {
        title: qsTr("Layout")

        SettingsRow {
            label: qsTr("Display line numbers")

            SettingsSwitch {
                objectName: "showLineNumbersSwitch"
                checked: EditorPreferences.showLineNumbers
                onToggled: EditorPreferences.showLineNumbers = checked
            }
        }

        SettingsRow {
            label: qsTr("Gutter position (px)")

            TextField {
                id: gutterPositionField
                width: parent.width
                text: "" + EditorPreferences.gutterPositionPx
                inputMethodHints: Qt.ImhPreferNumbers
                validator: IntValidator { bottom: -9999; top: 9999 }

                background: Rectangle {
                    implicitHeight: 32
                    radius: ThemeManager.radiusSmall
                    color: gutterPositionField.activeFocus ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
                    border.width: 1
                    border.color: ThemeManager.border
                }

                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeSmall
                verticalAlignment: Text.AlignVCenter
                leftPadding: 8

                onEditingFinished: {
                    const parsed = parseInt(text, 10)
                    EditorPreferences.gutterPositionPx = isNaN(parsed) ? 0 : parsed
                    text = "" + EditorPreferences.gutterPositionPx
                }

                Connections {
                    target: EditorPreferences
                    function onGutterPositionPxChanged() {
                        if (gutterPositionField.activeFocus) return
                        gutterPositionField.text = "" + EditorPreferences.gutterPositionPx
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Positive values move the gutter right; negative values move it left.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("To Do behavior")

        SettingsRow {
            label: qsTr("Grey out checked items")

            SettingsSwitch {
                id: todoGreyCheckedItemsSwitch
                checked: EditorPreferences.todoGreyCheckedItems
                onToggled: EditorPreferences.todoGreyCheckedItems = checked
            }
        }

        SettingsRow {
            label: qsTr("Strikethrough checked items")

            SettingsSwitch {
                id: todoStrikethroughCheckedItemsSwitch
                checked: EditorPreferences.todoStrikethroughCheckedItems
                onToggled: EditorPreferences.todoStrikethroughCheckedItems = checked
            }
        }
    }

    SettingsSection {
        title: qsTr("Statistics")

        SettingsRow {
            label: qsTr("Status bar location")
            controlWidth: 150

            SettingsComboBox {
                id: statsBarLocationCombo
                width: parent.width
                model: [
                    { text: qsTr("Under page title"), value: "title" },
                    { text: qsTr("Bottom"), value: "bottom" }
                ]
                textRole: "text"
                valueRole: "value"
                currentIndex: EditorPreferences.editorStatsBarLocation === "bottom" ? 1 : 0
                onActivated: function(index) {
                    EditorPreferences.editorStatsBarLocation = currentValue || "title"
                }

                Connections {
                    target: EditorPreferences
                    function onEditorStatsBarLocationChanged() {
                        statsBarLocationCombo.currentIndex = EditorPreferences.editorStatsBarLocation === "bottom" ? 1 : 0
                    }
                }
            }
        }

        SettingsRow {
            label: qsTr("Display block count")

            SettingsSwitch {
                checked: EditorPreferences.showBlockCount
                onToggled: EditorPreferences.showBlockCount = checked
            }
        }

        SettingsRow {
            label: qsTr("Display word count")

            SettingsSwitch {
                checked: EditorPreferences.showWordCount
                onToggled: EditorPreferences.showWordCount = checked
            }
        }

        SettingsRow {
            label: qsTr("Display character count")

            SettingsSwitch {
                checked: EditorPreferences.showCharacterCount
                onToggled: EditorPreferences.showCharacterCount = checked
            }
        }

        SettingsRow {
            label: qsTr("Display created date/time")

            SettingsSwitch {
                checked: EditorPreferences.showCreatedDateTime
                onToggled: EditorPreferences.showCreatedDateTime = checked
            }
        }

        SettingsRow {
            label: qsTr("Display last updated date/time")

            SettingsSwitch {
                checked: EditorPreferences.showUpdatedDateTime
                onToggled: EditorPreferences.showUpdatedDateTime = checked
            }
        }
    }
}
