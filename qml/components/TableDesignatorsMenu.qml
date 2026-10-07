import QtQuick
import QtQuick.Controls
import zinc

Menu {
    id: root
    property string pageId: ""
    readonly property string mode: EditorPreferences.tableHeaderMode(pageId)
    title: "Table designators"
    enabled: pageId !== ""
    palette.window: ThemeManager.surface
    palette.text: ThemeManager.text
    palette.buttonText: ThemeManager.text
    palette.highlight: ThemeManager.accent
    palette.highlightedText: ThemeManager.text

    MenuItem {
        objectName: "tableDesignatorsNever"
        text: "Never show"
        checkable: true
        autoExclusive: true
        checked: root.mode === "never"
        onTriggered: EditorPreferences.setTableHeaderMode(root.pageId, "never")
    }
    MenuItem {
        objectName: "tableDesignatorsFocus"
        text: "Show on table focus"
        checkable: true
        autoExclusive: true
        checked: root.mode === "focus"
        onTriggered: EditorPreferences.setTableHeaderMode(root.pageId, "focus")
    }
    MenuItem {
        objectName: "tableDesignatorsAlways"
        text: "Always show"
        checkable: true
        autoExclusive: true
        checked: root.mode === "always"
        onTriggered: EditorPreferences.setTableHeaderMode(root.pageId, "always")
    }
}
