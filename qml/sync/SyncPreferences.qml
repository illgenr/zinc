pragma Singleton
import QtQuick
import zinc

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
        || DataStore.syncSettingsPath !== ""
    property bool loadingSettings: false
    property bool autoSyncEnabled: true
    property var dismissedClientVersionMismatches: ({})

    function reloadSettings() {
        loadingSettings = true
        autoSyncEnabled = settingsEnabled ? DataStore.syncAutoSyncEnabled() : true
        dismissedClientVersionMismatches = settingsEnabled
            ? (DataStore.dismissedClientVersionMismatches() || ({}))
            : ({})
        loadingSettings = false
    }

    function isClientVersionMismatchDismissed(deviceId, localVersion, remoteVersion) {
        const id = (deviceId || "").trim()
        if (id === "") return false
        const token = DataStore.clientVersionMismatchKey(localVersion || "", remoteVersion || "")
        return (dismissedClientVersionMismatches[id] || "") === token
    }

    function dismissClientVersionMismatch(deviceId, localVersion, remoteVersion) {
        const id = (deviceId || "").trim()
        if (id === "") return false
        const token = DataStore.clientVersionMismatchKey(localVersion || "", remoteVersion || "")
        const next = Object.assign({}, dismissedClientVersionMismatches)
        next[id] = token
        dismissedClientVersionMismatches = next
        if (settingsEnabled && !DataStore.dismissClientVersionMismatch(id, localVersion || "", remoteVersion || "")) {
            reloadSettings()
            return false
        }
        return true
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
        function onDismissedClientVersionMismatchesChanged() { root.reloadSettings() }
    }
}
