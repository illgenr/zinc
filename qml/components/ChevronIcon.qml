import QtQuick
import QtQuick.Controls.impl

// Tintable up/down chevron. Drawn from an image because ▴/▾ render as tofu on Android fonts.
ColorImage {
    property int pixelSize: 16
    property string direction: "up" // "up" | "down"
    source: "qrc:/qt/qml/zinc/src/assets/chevron-up.svg"
    sourceSize: Qt.size(pixelSize, pixelSize)
    rotation: direction === "down" ? 180 : 0
}
