import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Asks whether the Android back button at the page tree should close the app.
// Dismissing it (back again, tap outside) keeps the app open and asks again next time.
ThemedDialog {
    id: root

    signal answered(bool closeApp, bool remember)

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    title: qsTr("Close Zinc?")
    width: Math.min(parent ? parent.width - ThemeManager.spacingLarge * 2 : 360, 360)
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onAboutToShow: dontAskAgain.checked = false

    function answer(closeApp) {
        const remember = dontAskAgain.checked
        close()
        answered(closeApp, remember)
    }

    ColumnLayout {
        width: parent.width
        spacing: ThemeManager.spacingMedium

        SettingsCheckBox {
            id: dontAskAgain
            objectName: "closeAppDontAskAgain"
            Layout.fillWidth: true
            text: qsTr("Don't ask again")
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("You can change this in Settings › General › Back button on page tree.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    footer: DialogButtonBox {
        Button {
            objectName: "closeAppStayButton"
            text: qsTr("Stay")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            onClicked: root.answer(false)
        }
        Button {
            objectName: "closeAppConfirmButton"
            text: qsTr("Close")
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            onClicked: root.answer(true)
        }
    }
}
