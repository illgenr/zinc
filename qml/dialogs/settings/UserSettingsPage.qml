import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import zinc

SettingsPage {
    id: page

    signal pairUser()

    property string statusMessage: ""
    property var profile: DataStore ? DataStore.currentUserProfile() : ({})
    property string profileMessage: ""

    property FileDialog avatarDialog: FileDialog {
        title: "Choose profile picture"
        nameFilters: ["Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp)", "All files (*)"]
        onAccepted: page.setAvatarFromFile(selectedFile)
    }

    function refreshProfile() {
        profile = DataStore ? DataStore.currentUserProfile() : ({})
    }

    function setAvatarFromFile(fileUrl) {
        const dataUrl = Clipboard.importAvatarImage(fileUrl)
        profileMessage = dataUrl !== "" && DataStore.setCurrentUserAvatar(dataUrl)
            ? "" : "Could not use that image"
    }

    property Connections profileConnections: Connections {
        target: DataStore
        function onCurrentUserProfileChanged() { page.refreshProfile() }
    }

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
        title: "Profile Picture"

        ColumnLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingMedium

                UserAvatar {
                    objectName: "profileAvatarPreview"
                    size: 64
                    name: userNameField.text
                    avatar: page.profile.avatar || ""
                    userColor: page.profile.color || ThemeManager.accent
                }

                Text {
                    Layout.fillWidth: true
                    text: "Shown to people you share pages with."
                    color: ThemeManager.textSecondary
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                SettingsButton {
                    objectName: "chooseProfilePictureButton"
                    text: "Choose Picture"
                    width: Math.min(180, Math.max(140, page.width - ThemeManager.spacingLarge * 2))
                    onClicked: page.avatarDialog.open()
                }

                SettingsButton {
                    objectName: "removeProfilePictureButton"
                    text: "Remove Picture"
                    enabled: !!page.profile.avatar
                    width: Math.min(180, Math.max(140, page.width - ThemeManager.spacingLarge * 2))
                    onClicked: DataStore.setCurrentUserAvatar("")
                }
            }

            Text {
                Layout.fillWidth: true
                text: page.profileMessage
                visible: page.profileMessage !== ""
                color: ThemeManager.danger
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: "Color (used when there is no picture)"
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Repeater {
                    model: DataStore ? DataStore.profileColorPalette() : []

                    delegate: AbstractButton {
                        required property string modelData
                        required property int index
                        readonly property bool selected: page.profile.color === modelData
                        objectName: "profileColorSwatch_" + index
                        width: 32
                        height: 32
                        Accessible.name: "Profile color " + modelData
                        onClicked: DataStore.setCurrentUserColor(modelData)

                        background: Rectangle {
                            radius: width / 2
                            color: parent.modelData
                            border.width: parent.selected || parent.visualFocus ? 3 : 0
                            border.color: ThemeManager.text
                        }
                    }
                }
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
