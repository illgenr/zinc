import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// The dialog an extension command asks for with showDialog. Zinc draws it: the title, text,
// single- and multi-line inputs, drop-downs and check boxes the command declared, plus its
// buttons and Cancel. All text is plain text; nothing from the extension is evaluated. A button
// sends the entered values to the controller (submitDialog), which reruns the command with them;
// Cancel and closing do nothing.
Popup {
    id: root
    objectName: "extensionDialog"

    property var controller: null

    property string commandTitle: ""
    property string dialogTitle: ""
    property var elements: []
    property var buttons: []
    // id -> current value of each input element.
    property var values: ({})

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    focus: true
    width: Math.min(460, parent ? parent.width - 2 * ThemeManager.spacingLarge : 460)
    padding: ThemeManager.spacingLarge
    closePolicy: Popup.CloseOnEscape

    // The values each element starts with (its default, the first option, unchecked, empty).
    function initialValues(list) {
        const out = {}
        for (const e of list) {
            if (e.type === "input") out[e.id] = e["default"] !== undefined ? e["default"] : ""
            else if (e.type === "choice") out[e.id] = e["default"] !== undefined ? e["default"] : e.options[0]
            else if (e.type === "checkbox") out[e.id] = e["default"] === true
        }
        return out
    }

    function show(dialog) {
        commandTitle = dialog.commandTitle
        dialogTitle = dialog.title
        elements = dialog.elements
        buttons = dialog.buttons
        values = initialValues(dialog.elements)
        open()
    }

    function setValue(id, value) {
        const next = Object.assign({}, values)
        next[id] = value
        values = next
    }

    function submit(buttonId) {
        if (controller) controller.submitDialog(buttonId, values)
        close()
    }

    function cancel() {
        if (controller) controller.cancelDialog()
        close()
    }

    onClosed: if (controller && controller.dialogOpen) controller.cancelDialog()

    Connections {
        target: root.controller
        function onDialogRequested(dialog) { root.show(dialog) }
        function onDialogOpenChanged() {
            if (!root.controller.dialogOpen && root.opened) root.close()
        }
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusLarge
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingMedium

        Text {
            objectName: "extensionDialogTitle"
            Layout.fillWidth: true
            text: root.dialogTitle
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeLarge
            font.bold: true
        }

        Repeater {
            model: root.elements
            delegate: Loader {
                required property var modelData
                Layout.fillWidth: true
                property var element: modelData
                sourceComponent: {
                    switch (modelData.type) {
                    case "text": return textElement
                    case "input": return modelData.multiline ? textAreaElement : inputElement
                    case "choice": return choiceElement
                    case "checkbox": return checkboxElement
                    }
                    return null
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Text {
                Layout.fillWidth: true
                text: root.commandTitle
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
            }
            Button {
                objectName: "extensionDialogCancelButton"
                text: qsTr("Cancel")
                onClicked: root.cancel()
            }
            Repeater {
                model: root.buttons
                delegate: Button {
                    required property var modelData
                    required property int index
                    objectName: "extensionDialogButton"
                    property string buttonId: modelData.id
                    text: modelData.label
                    highlighted: index === 0
                    onClicked: root.submit(modelData.id)
                }
            }
        }
    }

    Component {
        id: textElement
        Text {
            id: textRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionDialogText"
            width: parent ? parent.width : implicitWidth
            text: element.text !== undefined ? element.text : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
        }
    }

    Component {
        id: inputElement
        ColumnLayout {
            id: inputRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            width: parent ? parent.width : implicitWidth
            spacing: ThemeManager.spacingTiny
            Text {
                text: inputRoot.element.label !== undefined ? inputRoot.element.label : ""
                textFormat: Text.PlainText
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
            }
            TextField {
                objectName: "extensionDialogInput"
                property string elementId: inputRoot.element.id !== undefined ? inputRoot.element.id : ""
                Layout.fillWidth: true
                text: root.values[elementId] !== undefined ? root.values[elementId] : ""
                onTextEdited: root.setValue(elementId, text)
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textPlaceholder
                background: Rectangle {
                    color: ThemeManager.background
                    border.width: 1
                    border.color: parent.activeFocus ? ThemeManager.accent : ThemeManager.border
                    radius: ThemeManager.radiusSmall
                }
            }
        }
    }

    Component {
        id: textAreaElement
        ColumnLayout {
            id: areaRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            width: parent ? parent.width : implicitWidth
            spacing: ThemeManager.spacingTiny
            Text {
                text: areaRoot.element.label !== undefined ? areaRoot.element.label : ""
                textFormat: Text.PlainText
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 120
                TextArea {
                    objectName: "extensionDialogTextArea"
                    property string elementId: areaRoot.element.id !== undefined ? areaRoot.element.id : ""
                    text: root.values[elementId] !== undefined ? root.values[elementId] : ""
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    onTextChanged: if (activeFocus) root.setValue(elementId, text)
                    color: ThemeManager.text
                    background: Rectangle {
                        color: ThemeManager.background
                        border.width: 1
                        border.color: parent.activeFocus ? ThemeManager.accent : ThemeManager.border
                        radius: ThemeManager.radiusSmall
                    }
                }
            }
        }
    }

    Component {
        id: choiceElement
        ColumnLayout {
            id: choiceRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            width: parent ? parent.width : implicitWidth
            spacing: ThemeManager.spacingTiny
            Text {
                text: choiceRoot.element.label !== undefined ? choiceRoot.element.label : ""
                textFormat: Text.PlainText
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
            }
            SettingsComboBox {
                objectName: "extensionDialogChoice"
                property string elementId: choiceRoot.element.id !== undefined ? choiceRoot.element.id : ""
                Layout.fillWidth: true
                model: choiceRoot.element.options ? choiceRoot.element.options : []
                currentIndex: Math.max(0, model.indexOf(root.values[elementId]))
                onActivated: root.setValue(elementId, model[currentIndex])
            }
        }
    }

    Component {
        id: checkboxElement
        SettingsCheckBox {
            id: checkRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionDialogCheckbox"
            property string elementId: element.id !== undefined ? element.id : ""
            text: element.label !== undefined ? element.label : ""
            checked: root.values[elementId] === true
            onToggled: root.setValue(elementId, checked)
        }
    }
}
