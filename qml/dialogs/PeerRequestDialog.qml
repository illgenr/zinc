import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "../components/Placeholders.js" as Placeholders
import "../sync/PairingLogic.js" as PairingLogic

// A prompt about another device asking for something: who is asking (user and device), where
// from, what accepting does, and the caller's actions (DeviceActionButtons, primary first).
Dialog {
    id: root

    property string heading: ""
    property string message: ""
    property string deviceId: ""
    property string deviceName: ""
    property string userName: ""
    property string host: ""
    property int port: 0
    // Shown as its own row when set, e.g. the workspace a pairing joins.
    property string detailLabel: ""
    property string detailValue: ""
    default property alias actions: actionRow.data

    readonly property string shownDeviceName: Placeholders.deviceName(deviceName)
    readonly property string shownUserName: userName.trim()
    readonly property string endpoint: PairingLogic.endpointText(host, port)
    readonly property color badgeColor: Qt.hsla(PairingLogic.badgeHue(deviceId !== "" ? deviceId : deviceName),
                                                0.6, ThemeManager.isDark ? 0.62 : 0.45, 1)
    readonly property bool compact: availableWidth < 340

    function actionWidth(implicitWidth) {
        return compact ? actionRow.width : implicitWidth
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    padding: ThemeManager.spacingLarge
    width: Math.min(440, (parent ? parent.width : 440) - ThemeManager.spacingLarge * 2)
    standardButtons: Dialog.NoButton
    header: null
    footer: null

    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusLarge * 1.5
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingLarge

        Text {
            Layout.fillWidth: true
            text: root.heading
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeXLarge
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }

        Rectangle {
            objectName: "peerRequestIdentity"
            Layout.fillWidth: true
            implicitHeight: identityColumn.implicitHeight + ThemeManager.spacingMedium * 2
            radius: ThemeManager.radiusLarge
            color: ThemeManager.background
            border.width: 1
            border.color: ThemeManager.borderLight

            ColumnLayout {
                id: identityColumn
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingMedium

                RowLayout {
                    Layout.fillWidth: true
                    spacing: ThemeManager.spacingMedium

                    Rectangle {
                        Layout.alignment: Qt.AlignTop
                        implicitWidth: 44
                        implicitHeight: 44
                        radius: width / 2
                        color: Qt.alpha(root.badgeColor, 0.18)
                        border.width: 1
                        border.color: Qt.alpha(root.badgeColor, 0.45)

                        Text {
                            anchors.centerIn: parent
                            text: ((root.shownUserName !== "" ? root.shownUserName : root.shownDeviceName)
                                   .charAt(0) || "?").toUpperCase()
                            color: root.badgeColor
                            font.pixelSize: ThemeManager.fontSizeLarge
                            font.weight: Font.DemiBold
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2

                        // The user when known, otherwise the device leads.
                        Text {
                            objectName: "peerRequestPrimaryName"
                            Layout.fillWidth: true
                            text: root.shownUserName !== "" ? root.shownUserName : root.shownDeviceName
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeLarge
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        Text {
                            objectName: "peerRequestDeviceName"
                            Layout.fillWidth: true
                            visible: root.shownUserName !== ""
                            //: Under a user's name: %1 is the device they are using
                            text: qsTr("on %1").arg(root.shownDeviceName)
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeNormal
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: root.endpoint !== ""
                            text: root.endpoint
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            elide: Text.ElideRight
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    visible: root.detailValue !== ""
                    implicitHeight: 1
                    color: ThemeManager.borderLight
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: root.detailValue !== ""
                    spacing: ThemeManager.spacingSmall

                    Text {
                        text: root.detailLabel
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.detailValue
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeSmall
                        font.weight: Font.Medium
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideRight
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.message !== ""
            text: root.message
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            lineHeight: 1.15
            wrapMode: Text.Wrap
        }

        // Right to left so the first (primary) action sits at the trailing edge. Actions bind
        // width to `actionWidth(implicitWidth)` so compact prompts stack them full width.
        Flow {
            id: actionRow
            Layout.fillWidth: true
            Layout.topMargin: ThemeManager.spacingTiny
            layoutDirection: root.compact ? Qt.LeftToRight : Qt.RightToLeft
            spacing: ThemeManager.spacingSmall
        }
    }
}
