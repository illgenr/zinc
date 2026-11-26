pragma Singleton
import QtQuick
import QtCore

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    property string newPageShortcut: "Ctrl+N"
    property string openTodayShortcut: "Ctrl+Shift+D"
    property string newWindowShortcut: "Ctrl+Shift+N"
    property string findShortcut: "Ctrl+F"
    property string toggleSidebarShortcut: "Ctrl+\\"
    property string focusPageTreeShortcut: "Ctrl+E"
    property string openZincMenuShortcut: "Alt+F"
    property string openSettingsShortcut: "Ctrl+Alt+S"
    property string focusConsoleShortcut: "Ctrl+`"
    property string showShortcutHelpShortcut: "Ctrl+/"
    property string focusDocumentEndShortcut: "Ctrl+End"
    property string navigateBackShortcut: "Ctrl+Alt+Left"
    property string navigateForwardShortcut: "Ctrl+Alt+Right"
    property string navigateParentShortcut: "Ctrl+Alt+Up"
    property string openCurrentPageInNewTabShortcut: "Ctrl+T"
    property string closeEditorTabShortcut: "Ctrl+W"
    property string reopenClosedEditorTabShortcut: "Ctrl+Shift+T"
    property string previousEditorTabShortcut: "Ctrl+PgUp"
    property string nextEditorTabShortcut: "Ctrl+PgDown"
    property string increaseLayoutSizeShortcut: "Ctrl++"
    property string decreaseLayoutSizeShortcut: "Ctrl+-"

    property string boldShortcut: "Ctrl+B"
    property string italicShortcut: "Ctrl+I"
    property string underlineShortcut: "Ctrl+U"
    property string linkShortcut: "Ctrl+L"
    property string toggleFormatBarShortcut: "Ctrl+Shift+M"

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "Shortcuts"

            property string newPageShortcut: "Ctrl+N"
            property string openTodayShortcut: "Ctrl+Shift+D"
            property string newWindowShortcut: "Ctrl+Shift+N"
            property string findShortcut: "Ctrl+F"
            property string toggleSidebarShortcut: "Ctrl+\\"
            property string focusPageTreeShortcut: "Ctrl+E"
            property string openZincMenuShortcut: "Alt+F"
            property string openSettingsShortcut: "Ctrl+Alt+S"
            property string focusConsoleShortcut: "Ctrl+`"
            property string showShortcutHelpShortcut: "Ctrl+/"
            property string focusDocumentEndShortcut: "Ctrl+End"
            property string navigateBackShortcut: "Ctrl+Alt+Left"
            property string navigateForwardShortcut: "Ctrl+Alt+Right"
            property string navigateParentShortcut: "Ctrl+Alt+Up"
            property string openCurrentPageInNewTabShortcut: "Ctrl+T"
            property string closeEditorTabShortcut: "Ctrl+W"
            property string reopenClosedEditorTabShortcut: "Ctrl+Shift+T"
            property string previousEditorTabShortcut: "Ctrl+PgUp"
            property string nextEditorTabShortcut: "Ctrl+PgDown"
            property string increaseLayoutSizeShortcut: "Ctrl++"
            property string decreaseLayoutSizeShortcut: "Ctrl+-"

            property string boldShortcut: "Ctrl+B"
            property string italicShortcut: "Ctrl+I"
            property string underlineShortcut: "Ctrl+U"
            property string linkShortcut: "Ctrl+L"
            property string toggleFormatBarShortcut: "Ctrl+Shift+M"
        }

        onLoaded: {
            if (!item) return
            root.newPageShortcut = item.newPageShortcut
            root.openTodayShortcut = item.openTodayShortcut
            root.newWindowShortcut = item.newWindowShortcut
            root.findShortcut = item.findShortcut
            root.toggleSidebarShortcut = item.toggleSidebarShortcut
            root.focusPageTreeShortcut = item.focusPageTreeShortcut
            root.openZincMenuShortcut = item.openZincMenuShortcut
            root.openSettingsShortcut = item.openSettingsShortcut
            root.focusConsoleShortcut = item.focusConsoleShortcut
            root.showShortcutHelpShortcut = item.showShortcutHelpShortcut
            root.focusDocumentEndShortcut = item.focusDocumentEndShortcut
            root.navigateBackShortcut = item.navigateBackShortcut
            root.navigateForwardShortcut = item.navigateForwardShortcut
            root.navigateParentShortcut = item.navigateParentShortcut
            root.openCurrentPageInNewTabShortcut = item.openCurrentPageInNewTabShortcut
            root.closeEditorTabShortcut = item.closeEditorTabShortcut
            root.reopenClosedEditorTabShortcut = item.reopenClosedEditorTabShortcut
            root.previousEditorTabShortcut = item.previousEditorTabShortcut
            root.nextEditorTabShortcut = item.nextEditorTabShortcut
            root.increaseLayoutSizeShortcut = item.increaseLayoutSizeShortcut
            root.decreaseLayoutSizeShortcut = item.decreaseLayoutSizeShortcut
            root.boldShortcut = item.boldShortcut
            root.italicShortcut = item.italicShortcut
            root.underlineShortcut = item.underlineShortcut
            root.linkShortcut = item.linkShortcut
            root.toggleFormatBarShortcut = item.toggleFormatBarShortcut
        }
    }

    function syncRootFromSettings() {
        if (!settingsLoader.item) return
        if (root.newPageShortcut !== settingsLoader.item.newPageShortcut) root.newPageShortcut = settingsLoader.item.newPageShortcut
        if (root.openTodayShortcut !== settingsLoader.item.openTodayShortcut) root.openTodayShortcut = settingsLoader.item.openTodayShortcut
        if (root.newWindowShortcut !== settingsLoader.item.newWindowShortcut) root.newWindowShortcut = settingsLoader.item.newWindowShortcut
        if (root.findShortcut !== settingsLoader.item.findShortcut) root.findShortcut = settingsLoader.item.findShortcut
        if (root.toggleSidebarShortcut !== settingsLoader.item.toggleSidebarShortcut) root.toggleSidebarShortcut = settingsLoader.item.toggleSidebarShortcut
        if (root.focusPageTreeShortcut !== settingsLoader.item.focusPageTreeShortcut) root.focusPageTreeShortcut = settingsLoader.item.focusPageTreeShortcut
        if (root.openZincMenuShortcut !== settingsLoader.item.openZincMenuShortcut) root.openZincMenuShortcut = settingsLoader.item.openZincMenuShortcut
        if (root.openSettingsShortcut !== settingsLoader.item.openSettingsShortcut) root.openSettingsShortcut = settingsLoader.item.openSettingsShortcut
        if (root.focusConsoleShortcut !== settingsLoader.item.focusConsoleShortcut) root.focusConsoleShortcut = settingsLoader.item.focusConsoleShortcut
        if (root.showShortcutHelpShortcut !== settingsLoader.item.showShortcutHelpShortcut) root.showShortcutHelpShortcut = settingsLoader.item.showShortcutHelpShortcut
        if (root.focusDocumentEndShortcut !== settingsLoader.item.focusDocumentEndShortcut) root.focusDocumentEndShortcut = settingsLoader.item.focusDocumentEndShortcut
        if (root.navigateBackShortcut !== settingsLoader.item.navigateBackShortcut) root.navigateBackShortcut = settingsLoader.item.navigateBackShortcut
        if (root.navigateForwardShortcut !== settingsLoader.item.navigateForwardShortcut) root.navigateForwardShortcut = settingsLoader.item.navigateForwardShortcut
        if (root.navigateParentShortcut !== settingsLoader.item.navigateParentShortcut) root.navigateParentShortcut = settingsLoader.item.navigateParentShortcut
        if (root.openCurrentPageInNewTabShortcut !== settingsLoader.item.openCurrentPageInNewTabShortcut) root.openCurrentPageInNewTabShortcut = settingsLoader.item.openCurrentPageInNewTabShortcut
        if (root.closeEditorTabShortcut !== settingsLoader.item.closeEditorTabShortcut) root.closeEditorTabShortcut = settingsLoader.item.closeEditorTabShortcut
        if (root.reopenClosedEditorTabShortcut !== settingsLoader.item.reopenClosedEditorTabShortcut) root.reopenClosedEditorTabShortcut = settingsLoader.item.reopenClosedEditorTabShortcut
        if (root.previousEditorTabShortcut !== settingsLoader.item.previousEditorTabShortcut) root.previousEditorTabShortcut = settingsLoader.item.previousEditorTabShortcut
        if (root.nextEditorTabShortcut !== settingsLoader.item.nextEditorTabShortcut) root.nextEditorTabShortcut = settingsLoader.item.nextEditorTabShortcut
        if (root.increaseLayoutSizeShortcut !== settingsLoader.item.increaseLayoutSizeShortcut) root.increaseLayoutSizeShortcut = settingsLoader.item.increaseLayoutSizeShortcut
        if (root.decreaseLayoutSizeShortcut !== settingsLoader.item.decreaseLayoutSizeShortcut) root.decreaseLayoutSizeShortcut = settingsLoader.item.decreaseLayoutSizeShortcut
        if (root.boldShortcut !== settingsLoader.item.boldShortcut) root.boldShortcut = settingsLoader.item.boldShortcut
        if (root.italicShortcut !== settingsLoader.item.italicShortcut) root.italicShortcut = settingsLoader.item.italicShortcut
        if (root.underlineShortcut !== settingsLoader.item.underlineShortcut) root.underlineShortcut = settingsLoader.item.underlineShortcut
        if (root.linkShortcut !== settingsLoader.item.linkShortcut) root.linkShortcut = settingsLoader.item.linkShortcut
        if (root.toggleFormatBarShortcut !== settingsLoader.item.toggleFormatBarShortcut) root.toggleFormatBarShortcut = settingsLoader.item.toggleFormatBarShortcut
    }

    function syncSettingsFromRoot() {
        if (!settingsLoader.item) return
        if (settingsLoader.item.newPageShortcut !== root.newPageShortcut) settingsLoader.item.newPageShortcut = root.newPageShortcut
        if (settingsLoader.item.openTodayShortcut !== root.openTodayShortcut) settingsLoader.item.openTodayShortcut = root.openTodayShortcut
        if (settingsLoader.item.newWindowShortcut !== root.newWindowShortcut) settingsLoader.item.newWindowShortcut = root.newWindowShortcut
        if (settingsLoader.item.findShortcut !== root.findShortcut) settingsLoader.item.findShortcut = root.findShortcut
        if (settingsLoader.item.toggleSidebarShortcut !== root.toggleSidebarShortcut) settingsLoader.item.toggleSidebarShortcut = root.toggleSidebarShortcut
        if (settingsLoader.item.focusPageTreeShortcut !== root.focusPageTreeShortcut) settingsLoader.item.focusPageTreeShortcut = root.focusPageTreeShortcut
        if (settingsLoader.item.openZincMenuShortcut !== root.openZincMenuShortcut) settingsLoader.item.openZincMenuShortcut = root.openZincMenuShortcut
        if (settingsLoader.item.openSettingsShortcut !== root.openSettingsShortcut) settingsLoader.item.openSettingsShortcut = root.openSettingsShortcut
        if (settingsLoader.item.focusConsoleShortcut !== root.focusConsoleShortcut) settingsLoader.item.focusConsoleShortcut = root.focusConsoleShortcut
        if (settingsLoader.item.showShortcutHelpShortcut !== root.showShortcutHelpShortcut) settingsLoader.item.showShortcutHelpShortcut = root.showShortcutHelpShortcut
        if (settingsLoader.item.focusDocumentEndShortcut !== root.focusDocumentEndShortcut) settingsLoader.item.focusDocumentEndShortcut = root.focusDocumentEndShortcut
        if (settingsLoader.item.navigateBackShortcut !== root.navigateBackShortcut) settingsLoader.item.navigateBackShortcut = root.navigateBackShortcut
        if (settingsLoader.item.navigateForwardShortcut !== root.navigateForwardShortcut) settingsLoader.item.navigateForwardShortcut = root.navigateForwardShortcut
        if (settingsLoader.item.navigateParentShortcut !== root.navigateParentShortcut) settingsLoader.item.navigateParentShortcut = root.navigateParentShortcut
        if (settingsLoader.item.openCurrentPageInNewTabShortcut !== root.openCurrentPageInNewTabShortcut) settingsLoader.item.openCurrentPageInNewTabShortcut = root.openCurrentPageInNewTabShortcut
        if (settingsLoader.item.closeEditorTabShortcut !== root.closeEditorTabShortcut) settingsLoader.item.closeEditorTabShortcut = root.closeEditorTabShortcut
        if (settingsLoader.item.reopenClosedEditorTabShortcut !== root.reopenClosedEditorTabShortcut) settingsLoader.item.reopenClosedEditorTabShortcut = root.reopenClosedEditorTabShortcut
        if (settingsLoader.item.previousEditorTabShortcut !== root.previousEditorTabShortcut) settingsLoader.item.previousEditorTabShortcut = root.previousEditorTabShortcut
        if (settingsLoader.item.nextEditorTabShortcut !== root.nextEditorTabShortcut) settingsLoader.item.nextEditorTabShortcut = root.nextEditorTabShortcut
        if (settingsLoader.item.increaseLayoutSizeShortcut !== root.increaseLayoutSizeShortcut) settingsLoader.item.increaseLayoutSizeShortcut = root.increaseLayoutSizeShortcut
        if (settingsLoader.item.decreaseLayoutSizeShortcut !== root.decreaseLayoutSizeShortcut) settingsLoader.item.decreaseLayoutSizeShortcut = root.decreaseLayoutSizeShortcut
        if (settingsLoader.item.boldShortcut !== root.boldShortcut) settingsLoader.item.boldShortcut = root.boldShortcut
        if (settingsLoader.item.italicShortcut !== root.italicShortcut) settingsLoader.item.italicShortcut = root.italicShortcut
        if (settingsLoader.item.underlineShortcut !== root.underlineShortcut) settingsLoader.item.underlineShortcut = root.underlineShortcut
        if (settingsLoader.item.linkShortcut !== root.linkShortcut) settingsLoader.item.linkShortcut = root.linkShortcut
        if (settingsLoader.item.toggleFormatBarShortcut !== root.toggleFormatBarShortcut) settingsLoader.item.toggleFormatBarShortcut = root.toggleFormatBarShortcut
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item
        function onNewPageShortcutChanged() { root.syncRootFromSettings() }
        function onOpenTodayShortcutChanged() { root.syncRootFromSettings() }
        function onNewWindowShortcutChanged() { root.syncRootFromSettings() }
        function onFindShortcutChanged() { root.syncRootFromSettings() }
        function onToggleSidebarShortcutChanged() { root.syncRootFromSettings() }
        function onFocusPageTreeShortcutChanged() { root.syncRootFromSettings() }
        function onOpenZincMenuShortcutChanged() { root.syncRootFromSettings() }
        function onOpenSettingsShortcutChanged() { root.syncRootFromSettings() }
        function onFocusConsoleShortcutChanged() { root.syncRootFromSettings() }
        function onShowShortcutHelpShortcutChanged() { root.syncRootFromSettings() }
        function onFocusDocumentEndShortcutChanged() { root.syncRootFromSettings() }
        function onNavigateBackShortcutChanged() { root.syncRootFromSettings() }
        function onNavigateForwardShortcutChanged() { root.syncRootFromSettings() }
        function onNavigateParentShortcutChanged() { root.syncRootFromSettings() }
        function onOpenCurrentPageInNewTabShortcutChanged() { root.syncRootFromSettings() }
        function onCloseEditorTabShortcutChanged() { root.syncRootFromSettings() }
        function onReopenClosedEditorTabShortcutChanged() { root.syncRootFromSettings() }
        function onPreviousEditorTabShortcutChanged() { root.syncRootFromSettings() }
        function onNextEditorTabShortcutChanged() { root.syncRootFromSettings() }
        function onIncreaseLayoutSizeShortcutChanged() { root.syncRootFromSettings() }
        function onDecreaseLayoutSizeShortcutChanged() { root.syncRootFromSettings() }
        function onBoldShortcutChanged() { root.syncRootFromSettings() }
        function onItalicShortcutChanged() { root.syncRootFromSettings() }
        function onUnderlineShortcutChanged() { root.syncRootFromSettings() }
        function onLinkShortcutChanged() { root.syncRootFromSettings() }
        function onToggleFormatBarShortcutChanged() { root.syncRootFromSettings() }
    }

    Connections {
        target: root
        enabled: settingsLoader.item
        function onNewPageShortcutChanged() { root.syncSettingsFromRoot() }
        function onOpenTodayShortcutChanged() { root.syncSettingsFromRoot() }
        function onNewWindowShortcutChanged() { root.syncSettingsFromRoot() }
        function onFindShortcutChanged() { root.syncSettingsFromRoot() }
        function onToggleSidebarShortcutChanged() { root.syncSettingsFromRoot() }
        function onFocusPageTreeShortcutChanged() { root.syncSettingsFromRoot() }
        function onOpenZincMenuShortcutChanged() { root.syncSettingsFromRoot() }
        function onOpenSettingsShortcutChanged() { root.syncSettingsFromRoot() }
        function onFocusConsoleShortcutChanged() { root.syncSettingsFromRoot() }
        function onShowShortcutHelpShortcutChanged() { root.syncSettingsFromRoot() }
        function onFocusDocumentEndShortcutChanged() { root.syncSettingsFromRoot() }
        function onNavigateBackShortcutChanged() { root.syncSettingsFromRoot() }
        function onNavigateForwardShortcutChanged() { root.syncSettingsFromRoot() }
        function onNavigateParentShortcutChanged() { root.syncSettingsFromRoot() }
        function onOpenCurrentPageInNewTabShortcutChanged() { root.syncSettingsFromRoot() }
        function onCloseEditorTabShortcutChanged() { root.syncSettingsFromRoot() }
        function onReopenClosedEditorTabShortcutChanged() { root.syncSettingsFromRoot() }
        function onPreviousEditorTabShortcutChanged() { root.syncSettingsFromRoot() }
        function onNextEditorTabShortcutChanged() { root.syncSettingsFromRoot() }
        function onIncreaseLayoutSizeShortcutChanged() { root.syncSettingsFromRoot() }
        function onDecreaseLayoutSizeShortcutChanged() { root.syncSettingsFromRoot() }
        function onBoldShortcutChanged() { root.syncSettingsFromRoot() }
        function onItalicShortcutChanged() { root.syncSettingsFromRoot() }
        function onUnderlineShortcutChanged() { root.syncSettingsFromRoot() }
        function onLinkShortcutChanged() { root.syncSettingsFromRoot() }
        function onToggleFormatBarShortcutChanged() { root.syncSettingsFromRoot() }
    }
}
