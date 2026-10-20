import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import ".."

SettingsPage {
    id: page
    property LazyPopup aboutDialog: LazyPopup {
        parentItem: page
        component: Component { AboutDialog { parent: Overlay.overlay } }
    }

    function focusFirstControl() {
        updateButton.forceActiveFocus()
        return true
    }

    SettingsSection {
        title: qsTr("About Zinc")

        Text {
            text: "Zinc Notes" // i18n-ignore
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeXLarge
            font.weight: Font.Bold
        }

        Text {
            text: qsTr("Version %1").arg(AutoUpdater.currentVersion)
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("A local-first, peer-to-peer note-taking app with real-time collaboration.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        SettingsButton {
            text: qsTr("About Zinc and licenses")
            onClicked: aboutDialog.open()
        }

        SettingsButton {
            id: updateButton
            text: AutoUpdater.checking ? qsTr("Checking...") : qsTr("Check for updates")
            enabled: AutoUpdater.supported && !AutoUpdater.checking
            onClicked: AutoUpdater.checkForUpdates(true)
        }

        Text {
            Layout.fillWidth: true
            visible: !AutoUpdater.supported || AutoUpdater.errorString.length > 0
            text: !AutoUpdater.supported ? qsTr("Update checks are not available on this platform yet.") : AutoUpdater.errorString
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }
}
