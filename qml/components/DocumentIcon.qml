import QtQuick
import QtQuick.Controls.impl

// Tintable page glyph. Drawn from an image because U+1F5CE forces a slow font fallback scan.
ColorImage {
    property int pixelSize: 16
    source: "qrc:/qt/qml/zinc/src/assets/document.svg"
    sourceSize: Qt.size(pixelSize, pixelSize)
}
