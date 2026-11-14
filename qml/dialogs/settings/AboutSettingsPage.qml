import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import ".."

SettingsPage {
    id: page
    readonly property bool isMobileOs: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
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

        SettingsRow {
            // Android and iOS update through their stores.
            available: AutoUpdater.supported && !page.isMobileOs
            label: qsTr("Install updates")
            controlWidth: 190

            SettingsComboBox {
                id: installModeCombo
                objectName: "updateInstallModeCombo"
                width: parent.width
                textRole: "name"
                valueRole: "code"
                model: [
                    { code: "ask", name: qsTr("Ask me") },
                    { code: "automatic", name: qsTr("Automatically") },
                    { code: "manual", name: qsTr("Only when I check") }
                ]
                currentIndex: count > 0 ? indexOfValue(AutoUpdater.installMode) : -1
                onActivated: AutoUpdater.installMode = currentValue
            }
        }

        Text {
            Layout.fillWidth: true
            visible: AutoUpdater.supported && !page.isMobileOs && !AutoUpdater.canInstall
            text: qsTr("This copy of Zinc cannot update itself, so updates open the download page. Self-updating needs the Windows installer, the Linux AppImage, or the macOS app in a folder you can write to.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        Text {
            objectName: "updateDownloadProgress"
            Layout.fillWidth: true
            visible: AutoUpdater.downloading
            text: qsTr("Downloading Zinc %1… %2%").arg(AutoUpdater.latestVersion).arg(Math.round(AutoUpdater.downloadProgress * 100))
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        SettingsButton {
            objectName: "updateRestartButton"
            visible: AutoUpdater.readyToInstall
            text: qsTr("Restart to update")
            onClicked: AutoUpdater.restartNow()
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
