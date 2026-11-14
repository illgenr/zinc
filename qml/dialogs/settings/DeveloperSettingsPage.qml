import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page

    property bool developerConsoleEnabled: false

    signal developerConsoleToggleRequested(bool enabled)

    function focusFirstControl() {
        developerConsoleSwitch.forceActiveFocus()
        return true
    }

    SettingsSection {
        title: qsTr("Developer Tools")

        SettingsRow {
            label: qsTr("Developer console")

            SettingsSwitch {
                id: developerConsoleSwitch
                checked: page.developerConsoleEnabled
                onToggled: page.developerConsoleToggleRequested(checked)
            }
        }
    }

    SettingsSection {
        title: qsTr("Log Viewer")

        SettingsRow {
            label: qsTr("Read whole log file")

            SettingsSwitch {
                id: readWholeLogSwitch
                checked: GeneralPreferences.developerConsoleReadWholeLogFile
                onToggled: GeneralPreferences.developerConsoleReadWholeLogFile = checked
            }
        }

        SettingsRow {
            label: qsTr("Tail lines")
            available: !GeneralPreferences.developerConsoleReadWholeLogFile

            SpinBox {
                id: logTailLineCountSpinBox
                from: 1
                to: 10000
                stepSize: 50
                value: GeneralPreferences.developerConsoleLogTailLineCount
                editable: true

                validator: IntValidator {
                    bottom: logTailLineCountSpinBox.from
                    top: logTailLineCountSpinBox.to
                }

                valueFromText: function(text) {
                    const parsed = parseInt(text, 10)
                    if (isNaN(parsed)) return GeneralPreferences.developerConsoleLogTailLineCount
                    return Math.max(logTailLineCountSpinBox.from,
                                    Math.min(logTailLineCountSpinBox.to, parsed))
                }

                onValueModified: {
                    if (GeneralPreferences.developerConsoleLogTailLineCount !== value) {
                        GeneralPreferences.developerConsoleLogTailLineCount = value
                    }
                }
            }
        }
    }
}
