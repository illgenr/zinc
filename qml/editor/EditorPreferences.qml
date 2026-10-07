pragma Singleton
import QtQuick
import QtCore

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    property string tableHeaderModesJson: "{}"
    property int gutterPositionPx: 0
    property bool showLineNumbers: false
    property bool todoGreyCheckedItems: true
    property bool todoStrikethroughCheckedItems: true
    property bool showWordCount: false
    property bool showBlockCount: false
    property bool showCharacterCount: false
    property bool showCreatedDateTime: false
    property bool showUpdatedDateTime: false
    property string editorStatsBarLocation: "title"

    function tableHeaderMode(pageId) {
        const modes = JSON.parse(tableHeaderModesJson)
        return modes[pageId] || "focus"
    }

    function setTableHeaderMode(pageId, mode) {
        if (!pageId || ["never", "focus", "always"].indexOf(mode) < 0) return
        const modes = JSON.parse(tableHeaderModesJson)
        modes[pageId] = mode
        tableHeaderModesJson = JSON.stringify(modes)
    }

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "Editor"
            property string tableHeaderModesJson: "{}"
            property int gutterPositionPx: 0
            property bool showLineNumbers: false
            property bool todoGreyCheckedItems: true
            property bool todoStrikethroughCheckedItems: true
            property bool showWordCount: false
            property bool showBlockCount: false
            property bool showCharacterCount: false
            property bool showCreatedDateTime: false
            property bool showUpdatedDateTime: false
            property string editorStatsBarLocation: "title"
        }

        onLoaded: {
            if (item) {
                root.tableHeaderModesJson = item.tableHeaderModesJson
                root.gutterPositionPx = item.gutterPositionPx
                root.showLineNumbers = item.showLineNumbers
                root.todoGreyCheckedItems = item.todoGreyCheckedItems
                root.todoStrikethroughCheckedItems = item.todoStrikethroughCheckedItems
                root.showWordCount = item.showWordCount
                root.showBlockCount = item.showBlockCount
                root.showCharacterCount = item.showCharacterCount
                root.showCreatedDateTime = item.showCreatedDateTime
                root.showUpdatedDateTime = item.showUpdatedDateTime
                root.editorStatsBarLocation = item.editorStatsBarLocation || "title"
            }
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onTableHeaderModesJsonChanged() {
            root.tableHeaderModesJson = settingsLoader.item.tableHeaderModesJson
        }

        function onShowLineNumbersChanged() {
            root.showLineNumbers = settingsLoader.item.showLineNumbers
        }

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

        function onShowWordCountChanged() {
            if (root.showWordCount !== settingsLoader.item.showWordCount) {
                root.showWordCount = settingsLoader.item.showWordCount
            }
        }

        function onShowBlockCountChanged() {
            if (root.showBlockCount !== settingsLoader.item.showBlockCount) {
                root.showBlockCount = settingsLoader.item.showBlockCount
            }
        }

        function onShowCharacterCountChanged() {
            if (root.showCharacterCount !== settingsLoader.item.showCharacterCount) {
                root.showCharacterCount = settingsLoader.item.showCharacterCount
            }
        }

        function onShowCreatedDateTimeChanged() {
            if (root.showCreatedDateTime !== settingsLoader.item.showCreatedDateTime) {
                root.showCreatedDateTime = settingsLoader.item.showCreatedDateTime
            }
        }

        function onShowUpdatedDateTimeChanged() {
            if (root.showUpdatedDateTime !== settingsLoader.item.showUpdatedDateTime) {
                root.showUpdatedDateTime = settingsLoader.item.showUpdatedDateTime
            }
        }

        function onEditorStatsBarLocationChanged() {
            const nextLocation = settingsLoader.item.editorStatsBarLocation || "title"
            if (root.editorStatsBarLocation !== nextLocation) {
                root.editorStatsBarLocation = nextLocation
            }
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onTableHeaderModesJsonChanged() {
            if (settingsLoader.item) settingsLoader.item.tableHeaderModesJson = root.tableHeaderModesJson
        }

        function onShowLineNumbersChanged() {
            if (settingsLoader.item && settingsLoader.item.showLineNumbers !== root.showLineNumbers) {
                settingsLoader.item.showLineNumbers = root.showLineNumbers
            }
        }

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

        function onShowWordCountChanged() {
            if (settingsLoader.item && settingsLoader.item.showWordCount !== root.showWordCount) {
                settingsLoader.item.showWordCount = root.showWordCount
            }
        }

        function onShowBlockCountChanged() {
            if (settingsLoader.item && settingsLoader.item.showBlockCount !== root.showBlockCount) {
                settingsLoader.item.showBlockCount = root.showBlockCount
            }
        }

        function onShowCharacterCountChanged() {
            if (settingsLoader.item && settingsLoader.item.showCharacterCount !== root.showCharacterCount) {
                settingsLoader.item.showCharacterCount = root.showCharacterCount
            }
        }

        function onShowCreatedDateTimeChanged() {
            if (settingsLoader.item && settingsLoader.item.showCreatedDateTime !== root.showCreatedDateTime) {
                settingsLoader.item.showCreatedDateTime = root.showCreatedDateTime
            }
        }

        function onShowUpdatedDateTimeChanged() {
            if (settingsLoader.item && settingsLoader.item.showUpdatedDateTime !== root.showUpdatedDateTime) {
                settingsLoader.item.showUpdatedDateTime = root.showUpdatedDateTime
            }
        }

        function onEditorStatsBarLocationChanged() {
            if (settingsLoader.item && settingsLoader.item.editorStatsBarLocation !== root.editorStatsBarLocation) {
                settingsLoader.item.editorStatsBarLocation = root.editorStatsBarLocation
            }
        }
    }
}
