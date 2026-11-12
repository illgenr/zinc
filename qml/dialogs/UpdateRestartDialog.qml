import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Tells the user a downloaded update is ready and that Zinc will restart to install it.
// "Later" leaves the update to be installed when Zinc is next closed.
ThemedDialog {
    id: root

    property string latestVersion: ""

    signal restartChosen()

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    title: qsTr("Update ready")
    width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 420, 420)
    closePolicy: Popup.CloseOnEscape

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
            text: qsTr("Zinc %1 has been downloaded. Zinc will close and restart to finish installing it. Your notes are saved first.")
                  .arg(root.latestVersion)
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("If you choose Later, the update is installed the next time you close Zinc.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    footer: DialogButtonBox {
        Button {
            objectName: "updateRestartLaterButton"
            text: qsTr("Later")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            onClicked: root.close()
        }
        Button {
            objectName: "updateRestartNowButton"
            text: qsTr("Restart now")
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            onClicked: {
                root.close()
                root.restartChosen()
            }
        }
    }
}
