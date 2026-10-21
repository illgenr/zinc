import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page
    enabled: DataStore && DataStore.schemaVersion >= 0
    property var syncController: null
    property string pendingWorkspaceName: ""
    property string statusMessage: ""

    function syncFromController() {
        pendingWorkspaceName = page.syncController ? page.syncController.workspaceName : ""
    }

    function saveIdentity() {
        if (!page.syncController || !page.syncController.saveIdentity) {
            statusMessage = qsTr("Sync controller unavailable")
            return
        }
        if (!page.syncController.saveIdentity(pendingWorkspaceName, page.syncController.deviceName)) {
            statusMessage = qsTr("Failed to save workspace")
            return
        }
        page.syncFromController()
        statusMessage = page.syncController.syncing
                ? qsTr("Workspace saved and sync restarted.")
                : qsTr("Workspace saved.")
    }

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

    Component.onCompleted: syncFromController()
    onVisibleChanged: {
        if (visible) {
            syncFromController()
            statusMessage = ""
        }
    }

    SettingsSection {
        title: qsTr("Sync Settings")

        SettingsRow {
            label: qsTr("Enable sync")
            SettingsSwitch {
                id: syncEnabledSwitch
                checked: true
            }
        }

        SettingsRow {
            label: qsTr("Workspace name")

            TextField {
                id: workspaceNameField
                Layout.fillWidth: true
                text: page.pendingWorkspaceName
                placeholderText: qsTr("Unnamed workspace")
                onTextChanged: page.pendingWorkspaceName = text
                onAccepted: page.saveIdentity()
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            SettingsButton {
                text: qsTr("Save Workspace")
                enabled: page.pendingWorkspaceName.trim().length > 0
                onClicked: page.saveIdentity()
            }

            Text {
                visible: page.statusMessage !== ""
                text: page.statusMessage
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                verticalAlignment: Text.AlignVCenter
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

        SettingsRow {
            label: qsTr("Deleted pages history")

            SpinBox {
                id: deletedPagesRetentionSpin
                from: 0
                to: 10000
                value: DataStore ? DataStore.deletedPagesRetentionLimit() : 100
                editable: true

                Connections {
                    target: DataStore
                    function onDatabasePathChanged() {
                        deletedPagesRetentionSpin.value = DataStore.deletedPagesRetentionLimit()
                    }
                }

                onValueModified: {
                    if (DataStore) {
                        DataStore.setDeletedPagesRetentionLimit(value)
                    }
                }
            }
        }
    }
}
