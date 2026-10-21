import QtQuick

// Maps the mouse's back/forward side buttons to history navigation. A plain Item with a TapHandler
// (unlike a MouseArea) leaves clicks, hover and cursor shapes to the items beneath it.
Item {
    id: root

    signal backRequested()
    signal forwardRequested()

    TapHandler {
        enabled: root.enabled
        acceptedButtons: Qt.BackButton | Qt.ForwardButton
        onTapped: function(eventPoint, button) {
            if (button === Qt.BackButton) root.backRequested()
            else if (button === Qt.ForwardButton) root.forwardRequested()
        }
    }
}
