import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

// One device in the Devices settings page: a colored badge with a status dot, the name and
// details, and its actions. Narrow cards move the actions onto their own full-width row so
// the name and details always keep the card's width.
Rectangle {
    id: card
    objectName: "deviceCard"

    property string deviceId: ""
    property string title: ""
    property string subtitle: ""
    property string detail: ""
    // "connected", "available", "offline", "blocked" or "" (no status dot)
    property string status: ""
    property string statusText: ""
    // Shown in the badge instead of the title's initial.
    property string glyph: ""
    property string glyphToolTip: ""
    property alias glyphItem: badgeGlyph
    default property alias actions: actionRow.data

    readonly property bool compact: width < 460
    readonly property color statusColor: {
        if (status === "connected") return ThemeManager.success
        if (status === "available") return ThemeManager.accent
        if (status === "blocked") return ThemeManager.danger
        return ThemeManager.textMuted
    }
    // A stable, distinct hue per device so the same device is easy to spot across lists.
    readonly property color badgeColor: {
        if (status === "blocked") return ThemeManager.textMuted
        const key = deviceId !== "" ? deviceId : title
        let hash = 2166136261
        for (let i = 0; i < key.length; ++i) hash = Math.imul(hash ^ key.charCodeAt(i), 16777619)
        return Qt.hsla((hash >>> 0) % 360 / 360, 0.6, ThemeManager.isDark ? 0.62 : 0.45, 1)
    }

    Layout.fillWidth: true
    implicitHeight: grid.implicitHeight + ThemeManager.spacingMedium * 2
    radius: ThemeManager.radiusLarge
    color: hover.hovered ? ThemeManager.surfaceHover : ThemeManager.surface
    border.width: 1
    border.color: ThemeManager.borderLight

    Behavior on color { ColorAnimation { duration: ThemeManager.animationFast } }

    HoverHandler { id: hover }

    GridLayout {
        id: grid
        anchors.fill: parent
        anchors.margins: ThemeManager.spacingMedium
        columns: card.compact ? 2 : 3
        columnSpacing: ThemeManager.spacingMedium
        rowSpacing: ThemeManager.spacingMedium

        Item {
            id: badge
            Layout.row: 0
            Layout.column: 0
            Layout.alignment: Qt.AlignTop
            implicitWidth: 40
            implicitHeight: 40

            Rectangle {
                anchors.fill: parent
                radius: width / 2
                color: Qt.alpha(card.badgeColor, 0.18)
                border.width: 1
                border.color: Qt.alpha(card.badgeColor, 0.45)

                Text {
                    id: badgeGlyph
                    anchors.centerIn: parent
                    text: card.glyph !== "" ? card.glyph : (card.title.trim().charAt(0) || "?").toUpperCase()
                    color: card.badgeColor
                    font.pixelSize: card.glyph !== "" ? 20 : ThemeManager.fontSizeLarge
                    font.weight: Font.DemiBold

                    HoverHandler { id: glyphHover }
                    ToolTip.visible: card.glyphToolTip !== "" && glyphHover.hovered
                    ToolTip.text: card.glyphToolTip
                }
            }

            Rectangle {
                objectName: "deviceStatusDot"
                visible: card.status !== ""
                width: 12
                height: 12
                radius: 6
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: -1
                color: card.statusColor
                border.width: 2
                border.color: card.color

                SequentialAnimation on opacity {
                    running: card.status === "connected" && card.visible
                    loops: Animation.Infinite
                    alwaysRunToEnd: true
                    NumberAnimation { to: 0.45; duration: 1100; easing.type: Easing.InOutSine }
                    NumberAnimation { to: 1; duration: 1100; easing.type: Easing.InOutSine }
                }
            }
        }

        ColumnLayout {
            Layout.row: 0
            Layout.column: 1
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.alignment: Qt.AlignVCenter
            spacing: 3

            // Plain items rather than a layout: the pill follows the (elided) name, and nothing
            // here feeds an implicit width back into the card's layout.
            Item {
                id: titleRow
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                implicitHeight: Math.max(titleText.implicitHeight, statusPill.visible ? statusPill.implicitHeight : 0)

                Text {
                    id: titleText
                    objectName: "deviceCardTitle"
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, titleRow.width
                                    - (statusPill.visible ? statusPill.implicitWidth + ThemeManager.spacingSmall : 0))
                    text: card.title
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                Rectangle {
                    id: statusPill
                    objectName: "deviceStatusPill"
                    visible: card.statusText !== ""
                    x: titleText.width + ThemeManager.spacingSmall
                    anchors.verticalCenter: parent.verticalCenter
                    implicitWidth: pillText.implicitWidth + ThemeManager.spacingSmall * 2
                    implicitHeight: pillText.implicitHeight + 4
                    radius: height / 2
                    color: Qt.alpha(card.statusColor, 0.14)

                    Text {
                        id: pillText
                        anchors.centerIn: parent
                        text: card.statusText
                        color: card.status === "offline" ? ThemeManager.textSecondary : card.statusColor
                        font.pixelSize: Math.round(ThemeManager.fontSizeSmall * 0.92)
                        font.weight: Font.Medium
                    }
                }
            }

            Text {
                objectName: "deviceCardSubtitle"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                visible: text !== ""
                text: card.subtitle
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }

            Text {
                objectName: "deviceCardDetail"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                visible: text !== ""
                text: card.detail
                color: ThemeManager.textMuted
                font.family: ThemeManager.monoFontFamily
                font.pixelSize: Math.round(ThemeManager.fontSizeSmall * 0.92)
                elide: Text.ElideMiddle
                maximumLineCount: 1
            }
        }

        RowLayout {
            id: actionRow
            objectName: "deviceCardActions"
            Layout.row: card.compact ? 1 : 0
            Layout.column: card.compact ? 0 : 2
            Layout.columnSpan: card.compact ? 2 : 1
            Layout.fillWidth: card.compact
            Layout.alignment: Qt.AlignVCenter | Qt.AlignRight
            // Not visibleChildren: it stays empty while the card starts hidden (e.g. in a section
            // shown only once its list loads), which would keep the actions hidden for good.
            visible: children.length > 0
            spacing: ThemeManager.spacingSmall
        }
    }

    // Actions share the row evenly when stacked, and keep their natural size beside the text.
    function layoutActions() {
        for (const child of actionRow.children) {
            child.Layout.fillWidth = card.compact
            child.Layout.preferredWidth = card.compact ? 1 : -1
            if (child.touchSized !== undefined) child.touchSized = card.compact
        }
    }
    onCompactChanged: layoutActions()
    Component.onCompleted: layoutActions()
}
