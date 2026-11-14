import QtQuick
import QtQuick.Layouts
import zinc

ColumnLayout {
    id: root
    property string title: ""
    default property alias content: sectionContent.children
    // False hides the section and leaves it out of settings search.
    property bool available: true
    readonly property string searchKind: "section"
    readonly property string searchLabel: title

    Layout.fillWidth: true
    visible: available
    Layout.margins: ThemeManager.spacingMedium
    spacing: ThemeManager.spacingSmall

    Text {
        text: root.title
        color: ThemeManager.text
        font.pixelSize: ThemeManager.fontSizeNormal
        font.weight: Font.Medium
        Layout.fillWidth: true
        wrapMode: Text.Wrap
    }

    ColumnLayout {
        id: sectionContent
        Layout.fillWidth: true
        spacing: ThemeManager.spacingSmall
    }
}
