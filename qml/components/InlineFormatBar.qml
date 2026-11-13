import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Item {
    id: root


    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    property var getState: null // () => { text, selectionStart, selectionEnd, cursorPosition }
    property var applyState: null // (result) => void; result from InlineFormatting.wrapSelection
    property bool collapsed: ThemeManager.formattingBarCollapsed
    onCollapsedChanged: ThemeManager.formattingBarCollapsed = collapsed
    property bool mobileHidden: ThemeManager.mobileFormattingBarHidden
    onMobileHiddenChanged: ThemeManager.mobileFormattingBarHidden = mobileHidden
    readonly property bool _isMobile: PlatformInfo.os === "android" || PlatformInfo.os === "ios"
    visible: root._isMobile ? !root.mobileHidden : !root.collapsed

    readonly property int _mobileRowHeight: Math.round(44 * ThemeManager.fontMultiplier)
    readonly property int _mobilePadding: ThemeManager.spacingTiny
    readonly property int _verticalPadding: Math.max(1, Math.round(ThemeManager.spacingTiny / 2))
    readonly property int _desktopPadding: ThemeManager.spacingTiny

    // ToolBar's implicitHeight won't propagate through a custom Flickable contentItem unless we set it.
    implicitHeight: toolbar.implicitHeight
    implicitWidth: toolbar.implicitWidth

    function _safeCall(fn, fallback) {
        try { return fn ? fn() : fallback } catch (e) { return fallback }
    }

    function _stateOrNull() {
        const s = _safeCall(getState, null)
        if (!s) return null
        if (!("text" in s)) return null
        return s
    }

    function _apply(result) {
        if (!result) return
        if (applyState) applyState(result)
    }

    function _format(fmt, opts) {
        const s = _stateOrNull()
        if (!s) return
        const out = InlineRichText.applyFormat(
            s.text || "",
            ("runs" in s) ? (s.runs || []) : [],
            ("selectionStart" in s) ? s.selectionStart : -1,
            ("selectionEnd" in s) ? s.selectionEnd : -1,
            ("cursorPosition" in s) ? s.cursorPosition : 0,
            fmt || ({}),
            ("typingAttrs" in s) ? (s.typingAttrs || ({})) : ({})
        )
        if (out) out.tableFormat = fmt
        if (out && opts && opts.focusTarget) out.focusTarget = opts.focusTarget
        _apply(out)
    }

    function underline() { _format({ type: "underline", toggle: true }) }
    function bold() { _format({ type: "bold", toggle: true }) }
    function italic() { _format({ type: "italic", toggle: true }) }
    function strike() { _format({ type: "strike", toggle: true }) }
    function link() {
        const s = _stateOrNull()
        if (!s) return
        const text = s.text || ""
        const selectionStart = ("selectionStart" in s) ? s.selectionStart : -1
        const selectionEnd = ("selectionEnd" in s) ? s.selectionEnd : -1
        const cursorPosition = ("cursorPosition" in s) ? s.cursorPosition : 0

        const hasSelection = selectionStart >= 0 && selectionEnd >= 0 && selectionStart !== selectionEnd
        const a = hasSelection ? Math.max(0, Math.min(selectionStart, selectionEnd)) : Math.max(0, cursorPosition)
        const b = hasSelection ? Math.max(0, Math.max(selectionStart, selectionEnd)) : Math.max(0, cursorPosition)
        const selected = hasSelection ? text.substring(a, b) : ""

        const label = selected
        const href = selected
        const before = text.substring(0, a)
        const after = text.substring(b)
        const inserted = "[" + (label || "") + "](" + (href || "") + ")"
        const outText = before + inserted + after

        const hrefStart = before.length + inserted.indexOf("(") + 1
        const hrefEnd = before.length + inserted.indexOf(")")

        _apply({
            text: outText,
            selectionStart: hrefStart,
            selectionEnd: Math.max(hrefStart, hrefEnd),
            cursorPosition: hrefStart
        })
    }

    function fontFamily(family) {
        const f = (family || "").trim()
        if (f.length === 0) return
        _format({ type: "fontFamily", value: f }, { focusTarget: "toolbar" })
    }

    function fontSize(px) {
        const n = parseInt(px, 10)
        if (!isFinite(n) || n <= 0) return
        const pt = Math.max(1, Math.round(n * 0.75))
        _format({ type: "fontSizePt", value: pt }, { focusTarget: "toolbar" })
    }

    function textColor(hex) {
        const c = (hex || "").trim()
        if (c.length === 0) return
        _format({ type: "color", value: c })
    }

    ToolBar {
        id: toolbar
        readonly property int desktopMinWidth: 400
        anchors.left: root._isMobile ? parent.left : undefined
        anchors.right: root._isMobile ? parent.right : undefined
        anchors.horizontalCenter: root._isMobile ? undefined : parent.horizontalCenter
        width: root._isMobile
            ? parent.width
            : Math.min(parent.width,
                       Math.max(toolbar.desktopMinWidth,
                                (contentLoader.item ? Math.ceil(contentLoader.item.implicitWidth) : 220)
                                + root._desktopPadding * 2))
        implicitWidth: root._isMobile
            ? parent.width
            : Math.max(toolbar.desktopMinWidth,
                       (contentLoader.item ? Math.ceil(contentLoader.item.implicitWidth) : 400)
                       + root._desktopPadding * 2)
        implicitHeight: root._isMobile
            ? ((contentLoader.item ? contentLoader.item.implicitHeight : root._mobileRowHeight) + root._verticalPadding * 2)
            : (contentLoader.item ? contentLoader.item.implicitHeight + root._verticalPadding * 2 : 32)
        focusPolicy: Qt.NoFocus

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusSmall            
        }

        contentItem: Loader {
            id: contentLoader
            anchors.fill: parent
            anchors.margins: root._isMobile ? root._mobilePadding : root._desktopPadding
            anchors.topMargin: root._verticalPadding
            anchors.bottomMargin: root._verticalPadding
            sourceComponent: root._isMobile ? mobileContent : desktopContent
        }
    }

    Component {
        id: desktopContent

        Item {
            function controlNaturalWidth(child) {
                if (!child || child.visible === false) return 0
                const implicit = (("implicitWidth" in child) && child.implicitWidth > 0)
                    ? child.implicitWidth
                    : 0
                const explicit = (("width" in child) && child.width > 0)
                    ? child.width
                    : 0
                return Math.max(implicit, explicit)
            }

            readonly property int expandedNaturalWidth: {
                const kids = fullFlow.children || []
                let total = 0
                let count = 0
                for (let i = 0; i < kids.length; i++) {
                    const child = kids[i]
                    const w = controlNaturalWidth(child)
                    if (w <= 0) continue
                    total += Math.ceil(w)
                    count++
                }
                if (count > 1) total += (count - 1) * ThemeManager.spacingSmall
                return Math.max(400, total)
            }
            implicitWidth: expandedNaturalWidth
            implicitHeight: fullFlow.implicitHeight

            Flow {
                id: fullFlow
                anchors.verticalCenter: parent.verticalCenter
                visible: !root.collapsed
                width: parent.width
                spacing: ThemeManager.spacingSmall
                flow: Flow.LeftToRight

                property int controlHeight: Math.round(28 * ThemeManager.fontMultiplier)

                ToolButton {
                    text: "B"
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: root.bold()
                }
                ToolButton {
                    text: "I"
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        font.italic: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: root.italic()
                }
                ToolButton {
                    text: "U"
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: root.underline()
                }
                ToolButton {
                    text: "S"
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: root.strike()
                }
                ToolButton {
                    text: qsTr("Link")
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: root.link()
                }

                ToolButton {
                    text: qsTr("Color")
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: colorMenu.open()
                }

                SettingsComboBox {
                    id: fontCombo
                    width: Math.round(220 * ThemeManager.fontMultiplier)
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.StrongFocus
                    model: FontUtils.systemFontFamilies()
                    onActivated: function(index) {
                        root.fontFamily(fontCombo.textAt(index))
                        scheduleLater(() => fontCombo.forceActiveFocus())
                    }
                }

                SettingsComboBox {
                    id: sizeCombo
                    width: Math.round(90 * ThemeManager.fontMultiplier)
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.StrongFocus
                    model: [10, 12, 14, 16, 18, 20, 24, 32]
                    onActivated: function(index) {
                        root.fontSize(sizeCombo.textAt(index))
                        scheduleLater(() => sizeCombo.forceActiveFocus())
                    }
                }

                ToolButton {
                    text: "▴"
                    height: fullFlow.controlHeight
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive
                               : parent.hovered ? ThemeManager.surfaceHover
                                                : "transparent"
                    }
                    onClicked: root.collapsed = true
                }
            }
        }
    }

    Component {
        id: mobileContent

        Item {
            implicitWidth: root.collapsed ? collapsedRow.implicitWidth : fullFlow.implicitWidth
            implicitHeight: root.collapsed ? collapsedRow.implicitHeight : fullFlow.implicitHeight

            Row {
                id: collapsedRow
                visible: root.collapsed
                spacing: root._mobilePadding
                height: root._mobileRowHeight

                Label {
                    text: qsTr("Formatting")
                    color: ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeNormal
                    verticalAlignment: Text.AlignVCenter
                    height: parent.height
                }

                ToolButton {
                    text: "v"
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    height: root._mobileRowHeight
                    onClicked: root.collapsed = false
                }
            }

            Flow {
                id: fullFlow
                visible: !root.collapsed
                width: parent.width
                spacing: root._mobilePadding
                flow: Flow.LeftToRight

                ToolButton { text: "B"; font.bold: true; font.pixelSize: ThemeManager.fontSizeNormal; focusPolicy: Qt.NoFocus; height: root._mobileRowHeight; onClicked: root.bold() }
                ToolButton { text: "I"; font.italic: true; font.pixelSize: ThemeManager.fontSizeNormal; focusPolicy: Qt.NoFocus; height: root._mobileRowHeight; onClicked: root.italic() }
                ToolButton { text: "U"; font.pixelSize: ThemeManager.fontSizeNormal; focusPolicy: Qt.NoFocus; height: root._mobileRowHeight; onClicked: root.underline() }
                ToolButton { text: "S"; font.pixelSize: ThemeManager.fontSizeNormal; focusPolicy: Qt.NoFocus; height: root._mobileRowHeight; onClicked: root.strike() }

                ToolButton {
                    text: qsTr("Color")
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    height: root._mobileRowHeight
                    onClicked: colorMenu.open()
                }

                ToolButton {
                    text: "^"
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    height: root._mobileRowHeight
                    onClicked: root.collapsed = true
                }

                SettingsComboBox {
                    id: fontCombo
                    width: Math.min(parent.width, Math.round(200 * ThemeManager.fontMultiplier))
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    implicitHeight: root._mobileRowHeight
                    popup.z: 20000
                    model: [
                        ThemeManager.fontFamily,
                        ThemeManager.monoFontFamily,
                        "Sans Serif",
                        "Serif",
                        "Monospace"
                    ]
                    onActivated: root.fontFamily(currentText)
                }

                SettingsComboBox {
                    id: sizeCombo
                    width: Math.min(parent.width, Math.round(120 * ThemeManager.fontMultiplier))
                    font.pixelSize: ThemeManager.fontSizeNormal
                    focusPolicy: Qt.NoFocus
                    implicitHeight: root._mobileRowHeight
                    popup.z: 20000
                    model: [10, 12, 14, 16, 18, 20, 24, 32]
                    onActivated: root.fontSize(currentText)
                }
            }
        }
    }

    Menu {
        id: colorMenu
        y: toolbar.height
        x: 0

        function item(label, hex) {
            return { label: label, hex: hex }
        }

        Instantiator {
            model: [
                colorMenu.item(qsTr("Black"), "#000000"),
                colorMenu.item(qsTr("Gray"), "#6b7280"),
                colorMenu.item(qsTr("Red"), "#dc2626"),
                colorMenu.item(qsTr("Orange"), "#ea580c"),
                colorMenu.item(qsTr("Green"), "#16a34a"),
                colorMenu.item(qsTr("Blue"), "#2563eb"),
                colorMenu.item(qsTr("Purple"), "#7c3aed")
            ]
            delegate: MenuItem {
                text: modelData.label
                focusPolicy: Qt.NoFocus
                onTriggered: root.textColor(modelData.hex)
            }
            onObjectAdded: function(_, obj) { colorMenu.insertItem(colorMenu.count, obj) }
            onObjectRemoved: function(_, obj) { colorMenu.removeItem(obj) }
        }
    }
}
