pragma Singleton
import QtQuick
import QtCore

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    // When a page is created (new page / new child page), jump to it or stay on the current page.
    property bool jumpToNewPageOnCreate: true
    // If enabled on desktop, restore the previous window position on launch.
    property bool rememberWindowPositionOnStartup: true
    // Future settings toggle: page-tree keyboard typeahead title matching mode.
    property bool pageTreeTypeaheadCaseSensitive: false

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "General"
            property bool jumpToNewPageOnCreate: true
            property bool rememberWindowPositionOnStartup: true
            property bool pageTreeTypeaheadCaseSensitive: false
        }

        onLoaded: {
            if (item) {
                root.jumpToNewPageOnCreate = item.jumpToNewPageOnCreate
                root.rememberWindowPositionOnStartup = item.rememberWindowPositionOnStartup
                root.pageTreeTypeaheadCaseSensitive = item.pageTreeTypeaheadCaseSensitive
            }
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onJumpToNewPageOnCreateChanged() {
            if (root.jumpToNewPageOnCreate !== settingsLoader.item.jumpToNewPageOnCreate) {
                root.jumpToNewPageOnCreate = settingsLoader.item.jumpToNewPageOnCreate
            }
        }

        function onRememberWindowPositionOnStartupChanged() {
            if (root.rememberWindowPositionOnStartup !== settingsLoader.item.rememberWindowPositionOnStartup) {
                root.rememberWindowPositionOnStartup = settingsLoader.item.rememberWindowPositionOnStartup
            }
        }

        function onPageTreeTypeaheadCaseSensitiveChanged() {
            if (root.pageTreeTypeaheadCaseSensitive !== settingsLoader.item.pageTreeTypeaheadCaseSensitive) {
                root.pageTreeTypeaheadCaseSensitive = settingsLoader.item.pageTreeTypeaheadCaseSensitive
            }
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onJumpToNewPageOnCreateChanged() {
            if (settingsLoader.item && settingsLoader.item.jumpToNewPageOnCreate !== root.jumpToNewPageOnCreate) {
                settingsLoader.item.jumpToNewPageOnCreate = root.jumpToNewPageOnCreate
            }
        }

        function onRememberWindowPositionOnStartupChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.rememberWindowPositionOnStartup !== root.rememberWindowPositionOnStartup) {
                settingsLoader.item.rememberWindowPositionOnStartup = root.rememberWindowPositionOnStartup
            }
        }

        function onPageTreeTypeaheadCaseSensitiveChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.pageTreeTypeaheadCaseSensitive !== root.pageTreeTypeaheadCaseSensitive) {
                settingsLoader.item.pageTreeTypeaheadCaseSensitive = root.pageTreeTypeaheadCaseSensitive
            }
        }
    }
}
