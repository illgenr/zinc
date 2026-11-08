import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page

    function focusFirstControl() {
        const card = routeRepeater.count > 0 ? routeRepeater.itemAt(0) : null
        if (!card || !card.visible) return false
        card.focusFirstField()
        return true
    }

    component LabeledField: ColumnLayout {
        id: labeled
        property string label: ""
        property alias field: input
        property alias text: input.text
        property alias placeholderText: input.placeholderText
        property string fieldObjectName: ""
        signal edited(string text)

        Layout.fillWidth: true
        spacing: ThemeManager.spacingTiny

        Text {
            Layout.fillWidth: true
            text: labeled.label
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        TextField {
            id: input
            objectName: labeled.fieldObjectName
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            color: ThemeManager.text
            placeholderTextColor: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeNormal
            selectByMouse: true
            onTextEdited: labeled.edited(text)

            background: Rectangle {
                implicitHeight: 36
                color: ThemeManager.background
                border.width: 1
                border.color: input.activeFocus ? ThemeManager.accent : ThemeManager.border
                radius: ThemeManager.radiusSmall
            }
        }
    }

    SettingsSection {
        //: Settings section for large language model integration
        title: qsTr("LLM")

        Text {
            Layout.fillWidth: true
            text: qsTr("Save one or more OpenAI-compatible APIs. Chat blocks use the default unless you pick another in the block.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        Repeater {
            id: routeRepeater
            // An int model keeps the cards (and the field being typed in) alive while a route is edited.
            model: LlmPreferences.routes.length

            delegate: Rectangle {
                id: card
                objectName: "llmRouteCard"
                required property int index
                readonly property var route: LlmPreferences.routes[index] || ({ id: "", name: "", apiUrl: "", model: "" })
                readonly property bool isDefault: route.id === LlmPreferences.defaultRouteId

                function focusFirstField() { nameField.field.forceActiveFocus() }

                Layout.fillWidth: true
                implicitHeight: cardColumn.implicitHeight + ThemeManager.spacingMedium * 2
                radius: ThemeManager.radiusMedium
                color: ThemeManager.surface
                border.width: 1
                border.color: card.isDefault ? ThemeManager.accent : ThemeManager.border

                ColumnLayout {
                    id: cardColumn
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingMedium
                    spacing: ThemeManager.spacingSmall

                    LabeledField {
                        id: nameField
                        label: qsTr("Name")
                        fieldObjectName: "llmNameField"
                        text: card.route.name
                        placeholderText: LlmPreferences.routeLabel(card.route)
                        onEdited: function(text) { LlmPreferences.updateRoute(card.route.id, "name", text) }
                    }

                    LabeledField {
                        label: qsTr("API URL")
                        fieldObjectName: "llmApiUrlField"
                        text: card.route.apiUrl
                        placeholderText: "http://localhost:11434/v1" // i18n-ignore
                        onEdited: function(text) { LlmPreferences.updateRoute(card.route.id, "apiUrl", text) }
                    }

                    LabeledField {
                        label: qsTr("Model")
                        fieldObjectName: "llmModelField"
                        text: card.route.model
                        placeholderText: "llama3.2" // i18n-ignore
                        onEdited: function(text) { LlmPreferences.updateRoute(card.route.id, "model", text) }
                    }

                    LabeledField {
                        label: qsTr("Max tokens")
                        fieldObjectName: "llmMaxTokensField"
                        text: card.route.maxTokens
                        //: Placeholder of the Max tokens field; empty uses the server's own limit
                        placeholderText: qsTr("Server default")
                        field.inputMethodHints: Qt.ImhDigitsOnly
                        field.validator: RegularExpressionValidator { regularExpression: /[0-9]{0,7}/ }
                        onEdited: function(text) { LlmPreferences.updateRoute(card.route.id, "maxTokens", text) }
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: ThemeManager.spacingSmall

                        Text {
                            objectName: "llmDefaultBadge"
                            visible: card.isDefault
                            height: 36
                            verticalAlignment: Text.AlignVCenter
                            //: Marks the LLM API that chat blocks use unless they pick another
                            text: qsTr("Default")
                            color: ThemeManager.accent
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                        }

                        SettingsButton {
                            objectName: "llmMakeDefaultButton"
                            visible: !card.isDefault
                            text: qsTr("Make default")
                            onClicked: LlmPreferences.setDefaultRoute(card.route.id)
                        }

                        SettingsButton {
                            objectName: "llmRemoveRouteButton"
                            visible: LlmPreferences.routes.length > 1
                            text: qsTr("Remove")
                            textColor: ThemeManager.danger
                            onClicked: LlmPreferences.removeRoute(card.route.id)
                        }
                    }
                }
            }
        }

        SettingsButton {
            objectName: "llmAddRouteButton"
            text: qsTr("Add API")
            onClicked: {
                LlmPreferences.addRoute()
                Qt.callLater(function() {
                    const card = routeRepeater.itemAt(routeRepeater.count - 1)
                    if (card) card.focusFirstField()
                })
            }
        }

        SettingsRow {
            label: qsTr("Create next input after completion")

            SettingsSwitch {
                id: autoCreateInputSwitch
                objectName: "llmAutoCreateInputSwitch"
                checked: LlmPreferences.autoCreateInputAfterCompletion
                onToggled: LlmPreferences.autoCreateInputAfterCompletion = checked
            }
        }

        SettingsRow {
            //: How a chat reply's reasoning ("thinking") is kept on the page
            label: qsTr("Model reasoning")

            SettingsComboBox {
                id: thinkingTraceCombo
                objectName: "llmThinkingTraceCombo"
                model: [
                    { text: qsTr("Save collapsed"), value: "collapsed" },
                    { text: qsTr("Save expanded"), value: "expanded" },
                    //: Reasoning is shown while the reply streams, then removed
                    { text: qsTr("Don't save"), value: "discard" }
                ]
                textRole: "text"
                valueRole: "value"
                currentIndex: Math.max(0, ["collapsed", "expanded", "discard"].indexOf(LlmPreferences.thinkingTrace))
                onActivated: LlmPreferences.thinkingTrace = currentValue
            }
        }
    }
}
