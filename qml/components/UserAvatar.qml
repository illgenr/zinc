import QtQuick
import zinc

// Circular user badge: the profile picture when set, otherwise the user's initial on their color.
Rectangle {
    id: root

    property string name: ""
    property string avatar: ""
    property color userColor: ThemeManager.accent
    property int size: 24

    readonly property bool hasPicture: avatar !== "" && picture.status === Image.Ready

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size
    radius: size / 2
    color: hasPicture ? "transparent" : userColor

    Text {
        anchors.centerIn: parent
        visible: !root.hasPicture
        text: (root.name.trim().charAt(0) || "?").toUpperCase()
        color: "white"
        font.pixelSize: Math.max(8, Math.round(root.size * 0.5))
        font.bold: true
    }

    Image {
        id: picture
        objectName: "userAvatarPicture"
        anchors.fill: parent
        visible: root.hasPicture
        source: root.avatar
        sourceSize.width: root.size * 2
        sourceSize.height: root.size * 2
        fillMode: Image.PreserveAspectCrop
        smooth: true
        mipmap: true
    }
}
