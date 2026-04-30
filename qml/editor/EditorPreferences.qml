pragma Singleton
import QtQuick
import QtCore

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    property int gutterPositionPx: 0
    property bool todoGreyCheckedItems: true
    property bool todoStrikethroughCheckedItems: true

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "Editor"
            property int gutterPositionPx: 0
            property bool todoGreyCheckedItems: true
            property bool todoStrikethroughCheckedItems: true
        }

        onLoaded: {
            if (item) {
                root.gutterPositionPx = item.gutterPositionPx
                root.todoGreyCheckedItems = item.todoGreyCheckedItems
                root.todoStrikethroughCheckedItems = item.todoStrikethroughCheckedItems
            }
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onGutterPositionPxChanged() {
            if (root.gutterPositionPx !== settingsLoader.item.gutterPositionPx) {
                root.gutterPositionPx = settingsLoader.item.gutterPositionPx
            }
        }

        function onTodoGreyCheckedItemsChanged() {
            if (root.todoGreyCheckedItems !== settingsLoader.item.todoGreyCheckedItems) {
                root.todoGreyCheckedItems = settingsLoader.item.todoGreyCheckedItems
            }
        }

        function onTodoStrikethroughCheckedItemsChanged() {
            if (root.todoStrikethroughCheckedItems !== settingsLoader.item.todoStrikethroughCheckedItems) {
                root.todoStrikethroughCheckedItems = settingsLoader.item.todoStrikethroughCheckedItems
            }
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onGutterPositionPxChanged() {
            if (settingsLoader.item && settingsLoader.item.gutterPositionPx !== root.gutterPositionPx) {
                settingsLoader.item.gutterPositionPx = root.gutterPositionPx
            }
        }

        function onTodoGreyCheckedItemsChanged() {
            if (settingsLoader.item && settingsLoader.item.todoGreyCheckedItems !== root.todoGreyCheckedItems) {
                settingsLoader.item.todoGreyCheckedItems = root.todoGreyCheckedItems
            }
        }

        function onTodoStrikethroughCheckedItemsChanged() {
            if (settingsLoader.item && settingsLoader.item.todoStrikethroughCheckedItems !== root.todoStrikethroughCheckedItems) {
                settingsLoader.item.todoStrikethroughCheckedItems = root.todoStrikethroughCheckedItems
            }
        }
    }
}
