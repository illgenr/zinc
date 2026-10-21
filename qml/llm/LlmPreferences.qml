pragma Singleton
import QtQuick
import QtCore

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    property string apiUrl: "http://localhost:11434/v1"
    property string model: "llama3.2"
    property bool autoCreateInputAfterCompletion: true

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "LLM"
            property string apiUrl: "http://localhost:11434/v1"
            property string model: "llama3.2"
            property bool autoCreateInputAfterCompletion: true
        }

        onLoaded: {
            if (item) {
                root.apiUrl = item.apiUrl || root.apiUrl
                root.model = item.model || root.model
                root.autoCreateInputAfterCompletion = item.autoCreateInputAfterCompletion
            }
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onApiUrlChanged() {
            if (root.apiUrl !== settingsLoader.item.apiUrl) {
                root.apiUrl = settingsLoader.item.apiUrl
            }
        }

        function onModelChanged() {
            if (root.model !== settingsLoader.item.model) {
                root.model = settingsLoader.item.model
            }
        }

        function onAutoCreateInputAfterCompletionChanged() {
            if (root.autoCreateInputAfterCompletion !== settingsLoader.item.autoCreateInputAfterCompletion) {
                root.autoCreateInputAfterCompletion = settingsLoader.item.autoCreateInputAfterCompletion
            }
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onApiUrlChanged() {
            if (settingsLoader.item && settingsLoader.item.apiUrl !== root.apiUrl) {
                settingsLoader.item.apiUrl = root.apiUrl
            }
        }

        function onModelChanged() {
            if (settingsLoader.item && settingsLoader.item.model !== root.model) {
                settingsLoader.item.model = root.model
            }
        }

        function onAutoCreateInputAfterCompletionChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.autoCreateInputAfterCompletion !== root.autoCreateInputAfterCompletion) {
                settingsLoader.item.autoCreateInputAfterCompletion = root.autoCreateInputAfterCompletion
            }
        }
    }
}
