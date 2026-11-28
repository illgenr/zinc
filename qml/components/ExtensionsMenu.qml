import QtQuick
import QtQuick.Controls
import zinc

// "Extensions" submenu: every command of every enabled, valid package, grouped by package name,
// listed from registry metadata alone (extension code never runs to build it). Used by the Zinc
// menu and the editors' context menus; the owner reacts to commandTriggered and manageRequested.
//
// The submenu is present only where extensions are available (never on Android or iOS): the
// parent menu calls syncEntryVisibility(thisMenu) from onAboutToShow.
Menu {
    id: root

    objectName: "extensionsMenu"
    title: qsTr("Extensions")

    // The installed-extensions registry; tests inject their own.
    property var registry: ExtensionRegistry

    readonly property bool extensionsAvailable: registry.available
    // [{packageId, packageName, commands: [{packageId, commandId, title, capabilities}]}]
    readonly property var groups: registry.commandGroups
    // Flat rows for the delegates below: a header per package, then its commands.
    readonly property var rows: {
        const out = []
        for (const group of groups) {
            out.push({ header: true, text: group.packageName, packageId: group.packageId, commandId: "" })
            for (const command of group.commands) {
                out.push({ header: false, text: command.title, packageId: command.packageId,
                           commandId: command.commandId })
            }
        }
        return out
    }
    readonly property bool hasCommands: rows.length > 0
    // [{packageId, packageName, panelId, title, icon}]: panels of enabled packages, opened from the
    // "Panels" section below the commands.
    readonly property var panelEntries: registry.panels

    signal commandTriggered(string packageId, string commandId)
    signal manageRequested()
    signal panelRequested(string packageId, string panelId)

    palette.window: ThemeManager.surface
    palette.base: ThemeManager.surface
    palette.windowText: ThemeManager.text
    palette.text: ThemeManager.text
    palette.buttonText: ThemeManager.text
    palette.highlight: ThemeManager.surfaceHover
    palette.highlightedText: ThemeManager.text

    // Hides (or shows) this submenu's entry in `parentMenu`.
    function syncEntryVisibility(parentMenu) {
        for (let i = 0; i < parentMenu.count; i++) {
            const entry = parentMenu.itemAt(i)
            if (!entry || entry.subMenu !== root) continue
            entry.visible = extensionsAvailable
            entry.height = extensionsAvailable ? entry.implicitHeight : 0
        }
    }

    MenuItem {
        objectName: "extensionsEmptyItem"
        readonly property bool listed: !root.hasCommands
        visible: listed
        enabled: false
        text: qsTr("No extension commands")
    }

    Instantiator {
        model: root.rows
        delegate: MenuItem {
            required property var modelData
            objectName: modelData.header ? "extensionsHeaderItem" : "extensionsCommandItem"
            property string packageId: modelData.packageId
            property string commandId: modelData.commandId
            text: modelData.text
            enabled: !modelData.header
            font.bold: modelData.header
            palette.text: enabled ? ThemeManager.text : ThemeManager.textMuted
            palette.windowText: enabled ? ThemeManager.text : ThemeManager.textMuted
            onTriggered: root.commandTriggered(modelData.packageId, modelData.commandId)
        }
        onObjectAdded: function(index, object) { root.insertItem(index, object) }
        onObjectRemoved: function(index, object) { root.removeItem(object) }
    }

    MenuSeparator {
        objectName: "extensionsPanelsSeparator"
        visible: root.panelEntries.length > 0
        height: visible ? implicitHeight : 0
    }

    Instantiator {
        model: root.panelEntries
        delegate: MenuItem {
            required property var modelData
            objectName: "extensionsPanelItem"
            property string packageId: modelData.packageId
            property string panelId: modelData.panelId
            text: qsTr("Panel: %1").arg((modelData.icon ? modelData.icon + " " : "") + modelData.title)
            checkable: true
            checked: root.registry.activePanel.panelId === modelData.panelId
                && root.registry.activePanel.packageId === modelData.packageId
            // The check mark follows the registry, not the click.
            onTriggered: root.panelRequested(modelData.packageId, modelData.panelId)
        }
        onObjectAdded: function(index, object) { root.insertItem(root.count - 2, object) }
        onObjectRemoved: function(index, object) { root.removeItem(object) }
    }

    MenuSeparator {}

    MenuItem {
        objectName: "extensionsManageItem"
        text: qsTr("Manage Extensions…")
        onTriggered: root.manageRequested()
    }
}
