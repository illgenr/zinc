import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page

    signal pairUser()

    property string statusMessage: ""

    function refreshUserName() {
        userNameField.text = DataStore ? DataStore.currentUserName() : ""
    }

    function saveUsername() {
        const name = userNameField.text.trim()
        if (name === "") {
            statusMessage = "Username is required"
            return
        }
        DataStore.setCurrentUserName(name)
        userNameField.text = DataStore.currentUserName()
        statusMessage = "Username saved"
    }

    function focusFirstControl() {
        if (!userNameField || !userNameField.visible || !userNameField.enabled) return false
        userNameField.forceActiveFocus()
        userNameField.selectAll()
        return true
    }

    Component.onCompleted: refreshUserName()

    SettingsSection {
        title: "User"

        ColumnLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Text {
                Layout.fillWidth: true
                text: "Displayed username"
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            TextField {
                id: userNameField
                objectName: "userNameField"
                Layout.fillWidth: true
                selectByMouse: true
                placeholderText: "Username"
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeNormal
                onAccepted: page.saveUsername()

                background: Rectangle {
                    implicitHeight: 36
                    color: ThemeManager.background
                    border.width: 1
                    border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
                    radius: ThemeManager.radiusSmall
                }
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                SettingsButton {
                    text: "Save Username"
                    width: Math.min(180, Math.max(140, page.width - ThemeManager.spacingLarge * 2))
                    enabled: userNameField.text.trim().length > 0
                    onClicked: page.saveUsername()
                }
            }

            Text {
                Layout.fillWidth: true
                text: page.statusMessage
                visible: page.statusMessage !== ""
                color: page.statusMessage === "Username saved" ? ThemeManager.success : ThemeManager.danger
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }
        }
    }

    SettingsSection {
        title: "Shared Users"

        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            SettingsButton {
                text: "Pair"
                enabled: DataStore && DataStore.schemaVersion >= 0
                width: Math.min(180, Math.max(140, page.width - ThemeManager.spacingLarge * 2))
                onClicked: page.pairUser()
            }
        }
    }
}
