import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Settings > Extensions: the packages in this device's extensions folder, read from their
// manifests, with a switch to turn each one off. Nothing here runs extension code.
SettingsPage {
    id: page

    property var registry: ExtensionRegistry

    function focusFirstControl() {
        if (!page.registry.available) return false
        const firstSwitch = extensionList.itemAt(0)
        if (firstSwitch && firstSwitch.toggle.enabled) {
            firstSwitch.toggle.forceActiveFocus()
            return true
        }
        openFolderButton.forceActiveFocus()
        return true
    }

    function capabilityLabel(capability) {
        if (capability === "selection.read") return qsTr("Reads the selection")
        if (capability === "selection.replace") return qsTr("Replaces the selection")
        return capability
    }

    function commandSummary(command) {
        const caps = (command.capabilities || []).map(capabilityLabel)
        return caps.length > 0
            ? qsTr("%1 (%2)").arg(command.title).arg(caps.join(qsTr(", ")))
            : command.title
    }

    SettingsSection {
        title: qsTr("Extensions")

        Text {
            Layout.fillWidth: true
            text: page.registry.available
                  ? qsTr("Extensions add commands to Zinc. They are kept on this device and never sync to other devices.")
                  : qsTr("Extensions are not available in this version of Zinc.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Text {
            objectName: "extensionsDiscoveryDisabled"
            Layout.fillWidth: true
            visible: page.registry.available && page.registry.discoveryDisabled
            text: qsTr("Extensions are turned off for this session (ZINC_DISABLE_EXTENSIONS is set).")
            color: ThemeManager.danger
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("Extensions Folder")
        available: page.registry.available

        TextEdit {
            objectName: "extensionsFolderPath"
            Layout.fillWidth: true
            text: page.registry.directory
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            color: ThemeManager.textSecondary
            selectionColor: ThemeManager.accent
            font.pixelSize: ThemeManager.fontSizeSmall
        }

        RowLayout {
            spacing: ThemeManager.spacingSmall

            SettingsButton {
                id: openFolderButton
                objectName: "extensionsOpenFolderButton"
                text: qsTr("Open Folder")
                onClicked: page.registry.openDirectory()
            }

            SettingsButton {
                objectName: "extensionsReloadButton"
                text: qsTr("Reload")
                onClicked: page.registry.reload()
            }
        }
    }

    SettingsSection {
        title: qsTr("Installed Extensions")
        available: page.registry.available

        Text {
            objectName: "extensionsEmptyState"
            Layout.fillWidth: true
            visible: extensionList.count === 0
            text: qsTr("No extensions installed. To add one, copy its folder (with manifest.json and main.scm) into the extensions folder.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Repeater {
            id: extensionList
            model: page.registry.extensions

            delegate: Rectangle {
                id: card
                objectName: "extensionCard"

                required property var modelData
                property alias toggle: enabledSwitch
                readonly property string searchKind: "row"
                readonly property string searchLabel: modelData.name

                Layout.fillWidth: true
                implicitHeight: cardRow.implicitHeight + ThemeManager.spacingMedium * 2
                radius: ThemeManager.radiusLarge
                color: ThemeManager.surface
                border.width: 1
                border.color: modelData.valid ? ThemeManager.borderLight : ThemeManager.danger
                opacity: modelData.valid && !modelData.enabled ? 0.75 : 1

                RowLayout {
                    id: cardRow
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingMedium
                    spacing: ThemeManager.spacingMedium

                    Text {
                        Layout.alignment: Qt.AlignTop
                        text: "🧩" // i18n-ignore: icon glyph
                        font.pixelSize: 20
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            objectName: "extensionName"
                            Layout.fillWidth: true
                            text: card.modelData.version !== ""
                                  ? qsTr("%1 %2").arg(card.modelData.name).arg(card.modelData.version)
                                  : card.modelData.name
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.id !== "" ? card.modelData.id : card.modelData.folderName
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.WrapAnywhere
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: text !== ""
                            text: card.modelData.description
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        Repeater {
                            model: card.modelData.commands
                            delegate: Text {
                                objectName: "extensionCommand"
                                required property var modelData
                                Layout.fillWidth: true
                                text: qsTr("• %1").arg(page.commandSummary(modelData))
                                color: ThemeManager.textSecondary
                                font.pixelSize: ThemeManager.fontSizeSmall
                                wrapMode: Text.Wrap
                            }
                        }

                        Repeater {
                            model: card.modelData.issues
                            delegate: Text {
                                objectName: "extensionIssue"
                                required property var modelData
                                Layout.fillWidth: true
                                text: qsTr("%1: %2").arg(modelData.path).arg(modelData.message)
                                color: ThemeManager.danger
                                font.pixelSize: ThemeManager.fontSizeSmall
                                wrapMode: Text.Wrap
                            }
                        }
                    }

                    SettingsSwitch {
                        id: enabledSwitch
                        objectName: "extensionEnabledSwitch"
                        Layout.alignment: Qt.AlignTop
                        enabled: card.modelData.valid && !page.registry.discoveryDisabled
                        checked: card.modelData.enabled
                        Accessible.name: qsTr("Enable %1").arg(card.modelData.name)
                        onToggled: page.registry.setExtensionEnabled(card.modelData.id, checked)
                    }
                }
            }
        }
    }
}
