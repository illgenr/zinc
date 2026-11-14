import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Asks, for a newly found version, whether Zinc should update itself automatically.
// Yes installs this update (and with "Don't ask again" every later one without asking);
// No skips this version (and with "Don't ask again" turns off automatic checks).
// Dismissing it counts as No for this version without remembering.
ThemedDialog {
    id: root

    property string currentVersion: ""
    property string latestVersion: ""

    signal answered(bool install, bool remember)

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    title: qsTr("Update Zinc automatically?")
    width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 420, 420)
    closePolicy: Popup.CloseOnEscape

    onAboutToShow: dontAskAgain.checked = false
    onRejected: answered(false, false)

    function answer(install) {
        const remember = dontAskAgain.checked
        // Bypass onRejected: close() does not emit rejected.
        close()
        answered(install, remember)
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusLarge
    }

    ColumnLayout {
        width: parent.width
        spacing: ThemeManager.spacingMedium

        Text {
            Layout.fillWidth: true
            text: qsTr("Zinc %1 is available (you have %2). Do you want Zinc to download and install updates automatically? Zinc restarts to finish an update, and it tells you before it does.")
                  .arg(root.latestVersion).arg(root.currentVersion)
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        SettingsCheckBox {
            id: dontAskAgain
            objectName: "autoUpdateDontAskAgain"
            Layout.fillWidth: true
            text: qsTr("Don't ask again")
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("You can change this in Settings › About › Install updates.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    footer: DialogButtonBox {
        Button {
            objectName: "autoUpdateNoButton"
            text: qsTr("No")
            DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole
            onClicked: root.answer(false)
        }
        Button {
            objectName: "autoUpdateYesButton"
            text: qsTr("Yes")
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            onClicked: root.answer(true)
        }
    }
}
