import QtQuick
import QtQuick.Controls
import zinc

// Context menu entries that enabled extensions contribute ("contributes.contextMenu"): each is a
// command directly in the editor's right-click menu, not only in the Extensions submenu. An entry
// with when "selection" is left out unless the editor's captured target has selected text.
// Entries are inserted into `menu` right before `marker` (a MenuSeparator in that menu).
QtObject {
    id: root
    objectName: "extensionContextItems"

    property Menu menu: null
    property Item marker: null
    property var registry: ExtensionRegistry
    property bool hasSelection: false

    // [{packageId, commandId, title, when}] shown for the current selection.
    readonly property var rows: registry.available
        ? registry.contextMenuItems.filter(function(item) { return item.when === "always" || root.hasSelection })
        : []

    signal commandTriggered(string packageId, string commandId)

    function markerIndex() {
        if (!menu) return 0
        for (let i = 0; i < menu.count; i++) {
            if (marker && menu.itemAt(i) === marker) return i
        }
        return menu.count
    }

    property Instantiator entries: Instantiator {
        model: root.rows
        delegate: MenuItem {
            required property var modelData
            objectName: "extensionContextItem"
            property string packageId: modelData.packageId
            property string commandId: modelData.commandId
            text: modelData.title
            onTriggered: root.commandTriggered(modelData.packageId, modelData.commandId)
        }
        onObjectAdded: function(index, object) {
            if (root.menu) root.menu.insertItem(root.markerIndex(), object)
        }
        onObjectRemoved: function(index, object) {
            if (root.menu) root.menu.removeItem(object)
        }
    }
}
