import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// Transient, non-modal status of an extension command for one editor: a busy line with Cancel
// while it runs, then its plain-text message, error, or "result not applied" notice (with a
// Rerun button). Text from extension code is always shown as plain text.
Popup {
    id: root
    objectName: "extensionCommandNotice"

    property var controller: null
    property string kind: ""      // "busy", "message", "error", "stale", "info"
    property string message: ""
    property string packageId: ""
    property string commandId: ""

    signal rerunRequested(string packageId, string commandId)

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: parent.height - height - ThemeManager.spacingXXLarge
    width: Math.min(Math.max(360, content.implicitWidth + leftPadding + rightPadding),
                    parent.width - 2 * ThemeManager.spacingLarge)
    padding: ThemeManager.spacingMedium
    modal: false
    focus: false
    closePolicy: Popup.CloseOnEscape

    function show(notice) {
        kind = notice.kind
        message = notice.text
        packageId = notice.packageId || ""
        commandId = notice.commandId || ""
        open()
        hideTimer.restart()
    }

    Connections {
        target: root.controller
        function onNotice(notice) { root.show(notice) }
        function onBusyChanged() {
            if (root.controller.busy) {
                hideTimer.stop()
                root.kind = "busy"
                root.message = qsTr("Running “%1”…").arg(root.controller.busyTitle)
                root.open()
            } else if (root.kind === "busy") {
                root.close()
            }
        }
    }

    Timer {
        id: hideTimer
        interval: root.kind === "message" ? 12000 : 8000
        onTriggered: if (root.kind !== "busy") root.close()
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: root.kind === "error" ? ThemeManager.danger : ThemeManager.border
        radius: ThemeManager.radiusLarge
    }

    contentItem: RowLayout {
        id: content
        spacing: ThemeManager.spacingMedium

        BusyIndicator {
            running: root.kind === "busy"
            visible: running
            implicitWidth: 24
            implicitHeight: 24
        }

        Text {
            objectName: "extensionCommandNoticeText"
            Layout.fillWidth: true
            text: root.message
            textFormat: Text.PlainText
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Button {
            objectName: "extensionCommandCancelButton"
            visible: root.kind === "busy"
            text: qsTr("Cancel")
            onClicked: if (root.controller) root.controller.cancelAll()
        }

        Button {
            objectName: "extensionCommandRerunButton"
            visible: root.kind === "stale"
            text: qsTr("Run again")
            onClicked: {
                root.close()
                root.rerunRequested(root.packageId, root.commandId)
            }
        }

        Button {
            objectName: "extensionCommandDismissButton"
            visible: root.kind !== "busy"
            text: qsTr("Dismiss")
            onClicked: root.close()
        }
    }
}
