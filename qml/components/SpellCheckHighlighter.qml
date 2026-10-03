import QtQuick
import zinc

Item {
    id: root
    anchors.fill: parent
    property var textControl: parent
    property alias document: highlighter.document
    property alias runs: highlighter.runs
    property alias spellCheckEnabled: highlighter.spellCheckEnabled
    property alias misspellings: highlighter.misspellings
    property color spellingColor: ThemeManager.danger
    property var segments: []

    function refreshSegments() {
        if (!textControl || !visible || !spellCheckEnabled) {
            segments = []
            return
        }
        segments = highlighter.spellingSegments().map(segment => {
            const rect = textControl.positionToRectangle(segment.start)
            return { x: rect.x + Math.min(0, segment.advance),
                     y: rect.y + rect.height - 2,
                     width: Math.abs(segment.advance) }
        })
    }

    function scheduleRefresh() { Qt.callLater(refreshSegments) }
    onVisibleChanged: scheduleRefresh()
    onSpellCheckEnabledChanged: scheduleRefresh()
    Component.onCompleted: scheduleRefresh()

    InlineRichTextHighlighter {
        id: highlighter
        onMisspellingsChanged: root.scheduleRefresh()
    }

    Connections {
        target: root.textControl
        ignoreUnknownSignals: true
        function onTextChanged() { root.scheduleRefresh() }
        function onWidthChanged() { root.scheduleRefresh() }
        function onContentWidthChanged() { root.scheduleRefresh() }
        function onContentHeightChanged() { root.scheduleRefresh() }
        function onFontChanged() { root.scheduleRefresh() }
        function onPaddingChanged() { root.scheduleRefresh() }
    }

    Repeater {
        model: root.segments
        delegate: SpellingUnderline {
            required property var modelData
            x: modelData.x
            y: modelData.y
            width: modelData.width
            color: root.spellingColor
        }
    }
}
