import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page
    enabled: DataStore && DataStore.schemaVersion >= 0
    property var syncController: null
    function focusFirstControl() {
        if (!syncEnabledSwitch || !syncEnabledSwitch.visible || !syncEnabledSwitch.enabled) {
            console.log("SyncSettingsPage focus: syncEnabledSwitch unavailable visible=",
                        syncEnabledSwitch ? syncEnabledSwitch.visible : "n/a",
                        "enabled=", syncEnabledSwitch ? syncEnabledSwitch.enabled : "n/a")
            return false
        }
        console.log("SyncSettingsPage focus: focusing syncEnabledSwitch")
        syncEnabledSwitch.forceActiveFocus()
        return true
    }

    SettingsSection {
        title: qsTr("Sync Settings")

        SettingsRow {
            label: qsTr("Enable sync")
            SettingsSwitch {
                id: syncEnabledSwitch
                checked: page.syncController ? page.syncController.syncEnabled : true
                enabled: page.syncController !== null
                onToggled: page.syncController.syncEnabled = checked
            }
        }

        SettingsRow {
            label: qsTr("Auto sync")

            SettingsSwitch {
                id: autoSyncSwitch
                checked: SyncPreferences.autoSyncEnabled
                onToggled: SyncPreferences.autoSyncEnabled = checked
            }
        }
    }
}
