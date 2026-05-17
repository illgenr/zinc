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
        title: "LLM"

        SettingsRow {
            label: "API URL"

            TextField {
                id: apiUrlField
                objectName: "llmApiUrlField"
                Layout.fillWidth: true
                text: LlmPreferences.apiUrl
                placeholderText: "http://localhost:11434/v1"
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                selectByMouse: true
                onTextChanged: LlmPreferences.apiUrl = text
            }
        }

        SettingsRow {
            label: "Model"

            TextField {
                id: modelField
                objectName: "llmModelField"
                Layout.fillWidth: true
                text: LlmPreferences.model
                placeholderText: "llama3.2"
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                selectByMouse: true
                onTextChanged: LlmPreferences.model = text
            }
        }

        SettingsRow {
            label: "Create next input after completion"

            SettingsSwitch {
                id: autoCreateInputSwitch
                objectName: "llmAutoCreateInputSwitch"
                checked: LlmPreferences.autoCreateInputAfterCompletion
                onToggled: LlmPreferences.autoCreateInputAfterCompletion = checked
            }
        }
    }
}
