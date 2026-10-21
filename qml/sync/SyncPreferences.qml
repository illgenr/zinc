pragma Singleton
import QtQuick
import zinc

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
        || DataStore.syncSettingsPath !== ""
    property bool loadingSettings: false
    property bool autoSyncEnabled: true

    function reloadSettings() {
        loadingSettings = true
        autoSyncEnabled = settingsEnabled ? DataStore.syncAutoSyncEnabled() : true
        loadingSettings = false
    }

    onAutoSyncEnabledChanged: {
        if (!loadingSettings && settingsEnabled && !DataStore.setSyncAutoSyncEnabled(autoSyncEnabled)) {
            reloadSettings()
        }
    }

    Component.onCompleted: reloadSettings()

    Connections {
        target: DataStore
        function onDatabasePathChanged() { root.reloadSettings() }
        function onSyncAutoSyncEnabledChanged() { root.reloadSettings() }
    }
}
