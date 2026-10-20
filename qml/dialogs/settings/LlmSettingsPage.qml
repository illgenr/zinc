import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page

    function focusFirstControl() {
        if (!apiUrlField || !apiUrlField.visible || !apiUrlField.enabled) return false
        apiUrlField.forceActiveFocus()
        return true
    }

    SettingsSection {
        //: Settings section for large language model integration
        title: qsTr("LLM")

        SettingsRow {
            label: qsTr("API URL")

            TextField {
                id: apiUrlField
                objectName: "llmApiUrlField"
                Layout.fillWidth: true
                text: LlmPreferences.apiUrl
                placeholderText: "http://localhost:11434/v1" // i18n-ignore
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                selectByMouse: true
                onTextChanged: LlmPreferences.apiUrl = text
            }
        }

        SettingsRow {
            label: qsTr("Model")

            TextField {
                id: modelField
                objectName: "llmModelField"
                Layout.fillWidth: true
                text: LlmPreferences.model
                placeholderText: "llama3.2" // i18n-ignore
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                selectByMouse: true
                onTextChanged: LlmPreferences.model = text
            }
        }

        SettingsRow {
            label: qsTr("Create next input after completion")

            SettingsSwitch {
                id: autoCreateInputSwitch
                objectName: "llmAutoCreateInputSwitch"
                checked: LlmPreferences.autoCreateInputAfterCompletion
                onToggled: LlmPreferences.autoCreateInputAfterCompletion = checked
            }
        }
    }
}
