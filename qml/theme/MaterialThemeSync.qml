import QtQml
import zinc

// Synchronizes Material attached theme properties without statically importing
// QtQuick.Controls.Material, so desktop builds do not bundle or load Material.
QtObject {
    id: root

    property var targets: []
    property bool applyBackground: false
    property var _bridge: null

    function _syncBridge() {
        if (!_bridge) return
        _bridge.targets = root.targets || []
        _bridge.applyBackground = root.applyBackground
        _bridge.sync()
    }

    onTargetsChanged: _syncBridge()
    onApplyBackgroundChanged: _syncBridge()

    Component.onCompleted: {
        if (!PlatformInfo.usesMaterialStyle) return
        _bridge = Qt.createQmlObject(
            "import QtQml\n" +
            "import QtQuick.Controls.Material\n" +
            "import zinc\n" +
            "QtObject {\n" +
            "    id: bridge\n" +
            "    property var targets: []\n" +
            "    property bool applyBackground: false\n" +
            "    function sync() {\n" +
            "        if (!targets) return\n" +
            "        const theme = ThemeManager.isDark ? Material.Dark : Material.Light\n" +
            "        for (let i = 0; i < targets.length; ++i) {\n" +
            "            const target = targets[i]\n" +
            "            if (!target) continue\n" +
            "            target.Material.theme = theme\n" +
            "            target.Material.foreground = ThemeManager.text\n" +
            "            target.Material.accent = ThemeManager.accent\n" +
            "            if (applyBackground) target.Material.background = ThemeManager.surface\n" +
            "        }\n" +
            "    }\n" +
            "    property Connections _themeConnections: Connections {\n" +
            "        target: ThemeManager\n" +
            "        function onIsDarkChanged() { bridge.sync() }\n" +
            "        function onTextChanged() { bridge.sync() }\n" +
            "        function onAccentChanged() { bridge.sync() }\n" +
            "        function onSurfaceChanged() { if (bridge.applyBackground) bridge.sync() }\n" +
            "    }\n" +
            "}\n",
            root,
            Qt.resolvedUrl("MaterialThemeSyncBridge.qml")
        )
        _syncBridge()
    }

    Component.onDestruction: {
        if (_bridge) {
            _bridge.destroy()
            _bridge = null
        }
    }
}
