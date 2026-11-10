import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Dialog {
    id: root
    title: qsTr("About Zinc")
    anchors.centerIn: parent
    modal: true
    standardButtons: Dialog.Close
    width: Math.min(720, parent ? parent.width * 0.95 : 720)
    height: Math.min(640, parent ? parent.height * 0.9 : 640)

    // The title header and the Close button's footer are painted with palette.window.
    palette.window: ThemeManager.surface
    palette.windowText: ThemeManager.text
    palette.text: ThemeManager.text
    palette.buttonText: ThemeManager.text
    palette.button: ThemeManager.surface
    palette.base: ThemeManager.background
    palette.highlight: ThemeManager.surfaceActive
    palette.highlightedText: ThemeManager.text

    background: Rectangle {
        color: ThemeManager.surface
        border.color: ThemeManager.border
        radius: ThemeManager.radiusLarge
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingMedium

        Label {
            Layout.fillWidth: true
            text: qsTr("Zinc Notes · Version %1").arg(AutoUpdater.currentVersion)
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeLarge
            wrapMode: Text.Wrap
        }
        Label {
            Layout.fillWidth: true
            text: qsTr("Zinc is a local-first note-taking app for desktop and mobile. Organize notes in notebooks and nested pages, write with Markdown and rich content blocks, and find ideas with search and linked pages. Peer-to-peer sync and real-time collaboration keep your notes connected across devices.")
            color: ThemeManager.textSecondary
            wrapMode: Text.Wrap
        }
        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall
            Label {
                text: qsTr("Licenses")
                color: ThemeManager.text
                height: licenseSelector.height
                verticalAlignment: Text.AlignVCenter
            }
            ComboBox {
                id: licenseSelector
                objectName: "aboutLicenseSelector"
                width: Math.min(300, parent.width)
                model: [qsTr("Zinc — Copyright and license"), qsTr("GNU General Public License v3")]
            }
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            TextArea {
                objectName: "aboutLicenseText"
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                color: ThemeManager.text
                selectionColor: ThemeManager.surfaceActive
                selectedTextColor: ThemeManager.text
                textDocument.source: licenseSelector.currentIndex === 0
                                     ? "qrc:/zinc/licenses/license.txt"
                                     : "qrc:/zinc/licenses/LICENSES/GPL-3.0.txt"
                background: Rectangle {
                    color: ThemeManager.background
                    border.color: ThemeManager.border
                    radius: ThemeManager.radiusSmall
                }
            }
        }
    }
}
