import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// The side pane of the open extension panel ("contributes.panels"). Draws the elements the
// package last set with updatePanel: heading, text, list, table, code (monospace) and button.
// Everything is validated plain data drawn with Zinc's own components: no rich text, no links,
// nothing from the extension is evaluated. A button runs another command of the same package
// (commandRequested). Session state only; empty until a command fills it.
Rectangle {
    id: root
    objectName: "extensionPanel"

    property var registry: ExtensionRegistry

    readonly property var panel: registry.activePanel
    readonly property var content: registry.activePanelContent
    readonly property bool open: panel && panel.panelId !== undefined && panel.panelId !== ""

    signal commandRequested(string packageId, string commandId)
    signal closeRequested()

    color: ThemeManager.surface
    visible: open

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingSmall

            Text {
                objectName: "extensionPanelTitle"
                Layout.fillWidth: true
                text: (root.open && panel.icon ? panel.icon + "  " : "") + (root.open ? panel.title : "")
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeLarge
                font.bold: true
            }
            ToolButton {
                objectName: "extensionPanelCloseButton"
                text: "✕"
                palette.buttonText: ThemeManager.textSecondary
                Accessible.name: qsTr("Close panel")
                onClicked: root.closeRequested()
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: ThemeManager.border }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: parent.width
                spacing: ThemeManager.spacingMedium

                Text {
                    objectName: "extensionPanelEmpty"
                    Layout.fillWidth: true
                    Layout.margins: ThemeManager.spacingMedium
                    visible: root.content.length === 0
                    text: qsTr("Nothing to show yet.")
                    color: ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeNormal
                    wrapMode: Text.Wrap
                }

                Repeater {
                    model: root.content
                    delegate: Loader {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.leftMargin: ThemeManager.spacingMedium
                        Layout.rightMargin: ThemeManager.spacingMedium
                        sourceComponent: {
                            switch (modelData.type) {
                            case "heading": return headingElement
                            case "text": return textElement
                            case "list": return listElement
                            case "table": return tableElement
                            case "code": return codeElement
                            case "button": return buttonElement
                            }
                            return null
                        }
                        property var element: modelData
                    }
                }
            }
        }
    }

    Component {
        id: headingElement
        Text {
            id: headingRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionPanelHeading"
            width: parent ? parent.width : implicitWidth
            text: element.text !== undefined ? element.text : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeLarge
            font.bold: true
        }
    }

    Component {
        id: textElement
        Text {
            id: textRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionPanelText"
            width: parent ? parent.width : implicitWidth
            text: element.text !== undefined ? element.text : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
        }
    }

    Component {
        id: listElement
        Column {
            id: listRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionPanelList"
            width: parent ? parent.width : implicitWidth
            spacing: ThemeManager.spacingTiny
            Repeater {
                model: listRoot.element.items ? listRoot.element.items : []
                delegate: Text {
                    required property var modelData
                    width: parent.width
                    text: "•  " + modelData
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                }
            }
        }
    }

    Component {
        id: tableElement
        Column {
            id: table
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionPanelTable"
            width: parent ? parent.width : implicitWidth
            readonly property var columns: table.element.columns ? table.element.columns : []
            readonly property var rows: table.element.rows ? table.element.rows : []
            readonly property int columnCount: columns.length
            readonly property real cellWidth: columnCount > 0 ? width / columnCount : width

            Row {
                objectName: "extensionPanelTableHeader"
                Repeater {
                    model: table.columns
                    delegate: Rectangle {
                        required property var modelData
                        width: table.cellWidth
                        height: headerText.implicitHeight + ThemeManager.spacingSmall
                        color: ThemeManager.surfaceActive
                        border.width: 1
                        border.color: ThemeManager.border
                        Text {
                            id: headerText
                            anchors.fill: parent
                            anchors.margins: ThemeManager.spacingTiny
                            text: modelData
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.bold: true
                        }
                    }
                }
            }
            Repeater {
                model: table.rows
                delegate: Row {
                    required property var modelData
                    objectName: "extensionPanelTableRow"
                    Repeater {
                        model: modelData
                        delegate: Rectangle {
                            required property var modelData
                            width: table.cellWidth
                            height: cellText.implicitHeight + ThemeManager.spacingSmall
                            color: "transparent"
                            border.width: 1
                            border.color: ThemeManager.border
                            Text {
                                id: cellText
                                objectName: "extensionPanelTableCell"
                                anchors.fill: parent
                                anchors.margins: ThemeManager.spacingTiny
                                text: modelData
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: ThemeManager.text
                                font.pixelSize: ThemeManager.fontSizeNormal
                            }
                        }
                    }
                }
            }
        }
    }

    Component {
        id: codeElement
        Rectangle {
            id: codeRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionPanelCode"
            width: parent ? parent.width : implicitWidth
            implicitHeight: codeText.implicitHeight + ThemeManager.spacingSmall * 2
            color: ThemeManager.codeBackground
            border.width: 1
            border.color: ThemeManager.codeBorder
            radius: ThemeManager.radiusSmall
            Text {
                id: codeText
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingSmall
                text: codeRoot.element.text !== undefined ? codeRoot.element.text : ""
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                color: ThemeManager.text
                font.family: ThemeManager.monoFontFamily
                font.pixelSize: ThemeManager.fontSizeNormal
            }
        }
    }

    Component {
        id: buttonElement
        Button {
            id: buttonRoot
            readonly property var element: parent && parent.element ? parent.element : ({})
            objectName: "extensionPanelButton"
            text: element.label !== undefined ? element.label : ""
            property string commandId: element.command !== undefined ? element.command : ""
            onClicked: root.commandRequested(root.panel.packageId, commandId)
        }
    }
}
