pragma Singleton
import QtQuick
import QtCore
import zinc

Item {
    id: root
    
    // Persistent settings (disabled in headless tests)
    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            id: settings
            category: "Appearance"
            property int themeMode: ThemeManager.Mode.Dark
            property int fontScale: ThemeManager.FontScale.Medium
            property bool formattingBarCollapsed: false
            property bool mobileFormattingBarHidden: false
            property int layoutPadding: ThemeManager.LayoutPadding.Normal
        }

        onLoaded: {
            if (item) {
                root.currentMode = item.themeMode
                root.fontSizeScale = item.fontScale
                root.formattingBarCollapsed = item.formattingBarCollapsed
                root.mobileFormattingBarHidden = item.mobileFormattingBarHidden
                root.layoutPadding = item.layoutPadding
            }
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onThemeModeChanged() {
            if (root.currentMode !== settingsLoader.item.themeMode) {
                root.currentMode = settingsLoader.item.themeMode
            }
        }

        function onFormattingBarCollapsedChanged() {
            root.formattingBarCollapsed = settingsLoader.item.formattingBarCollapsed
        }

        function onMobileFormattingBarHiddenChanged() {
            root.mobileFormattingBarHidden = settingsLoader.item.mobileFormattingBarHidden
        }

        function onFontScaleChanged() {
            if (root.fontSizeScale !== settingsLoader.item.fontScale) {
                root.fontSizeScale = settingsLoader.item.fontScale
            }
        }

        function onLayoutPaddingChanged() {
            if (root.layoutPadding !== settingsLoader.item.layoutPadding) {
                root.layoutPadding = settingsLoader.item.layoutPadding
            }
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onCurrentModeChanged() {
            if (settingsLoader.item && settingsLoader.item.themeMode !== root.currentMode) {
                settingsLoader.item.themeMode = root.currentMode
            }
        }

        function onFormattingBarCollapsedChanged() {
            if (settingsLoader.item) settingsLoader.item.formattingBarCollapsed = root.formattingBarCollapsed
        }

        function onMobileFormattingBarHiddenChanged() {
            if (settingsLoader.item) settingsLoader.item.mobileFormattingBarHidden = root.mobileFormattingBarHidden
        }

        function onFontSizeScaleChanged() {
            if (settingsLoader.item && settingsLoader.item.fontScale !== root.fontSizeScale) {
                settingsLoader.item.fontScale = root.fontSizeScale
            }
        }

        function onLayoutPaddingChanged() {
            if (settingsLoader.item && settingsLoader.item.layoutPadding !== root.layoutPadding) {
                settingsLoader.item.layoutPadding = root.layoutPadding
            }
        }
    }
    
    // Theme modes
    enum Mode {
        Dark,
        Light,
        System
    }
    
    // Font size scales
    enum FontScale {
        Small,
        Medium,
        Large,
        ExtraSmall,
        ExtraLarge
    }
    
    // Padding density for list rows and action buttons
    enum LayoutPadding {
        Compact,
        Normal,
        Wide
    }

    property bool formattingBarCollapsed: false
    // Mobile always shows the (collapsible) bar unless hidden from the editor ⋯ menu.
    property bool mobileFormattingBarHidden: false
    property int layoutPadding: ThemeManager.LayoutPadding.Normal

    property int currentMode: ThemeManager.Mode.Dark
    property int fontSizeScale: ThemeManager.FontScale.Medium
    
    property bool isDark: {
        if (currentMode === ThemeManager.Mode.Light) return false
        if (currentMode === ThemeManager.Mode.Dark) return true
        // System mode - for now default to dark
        return true
    }
    
    function setMode(mode) {
        currentMode = mode
    }
    
    function setFontScale(scale) {
        fontSizeScale = scale
    }
    
    function setLayoutPadding(padding) {
        layoutPadding = padding
    }

    function adjustLayoutSize(delta) {
        const levels = [ThemeManager.FontScale.ExtraSmall, ThemeManager.FontScale.Small,
                        ThemeManager.FontScale.Medium, ThemeManager.FontScale.Large,
                        ThemeManager.FontScale.ExtraLarge]
        const index = levels.indexOf(fontSizeScale)
        setFontScale(levels[Math.max(0, Math.min(levels.length - 1, index + delta))])
    }

    // Font scale multiplier
    readonly property real fontMultiplier: {
        switch (fontSizeScale) {
            case ThemeManager.FontScale.ExtraSmall: return 0.75
            case ThemeManager.FontScale.ExtraLarge: return 1.3
            case ThemeManager.FontScale.Small: return 0.9
            case ThemeManager.FontScale.Large: return 1.15
            default: return 1.0
        }
    }
    
    readonly property real layoutPaddingMultiplier: {
        switch (layoutPadding) {
            case ThemeManager.LayoutPadding.Compact: return 0.5
            case ThemeManager.LayoutPadding.Wide: return 1.5
            default: return 1.0
        }
    }

    // Padding that follows both the layout size and the layout padding settings.
    function scaledPadding(base) {
        return Math.round(base * fontMultiplier * layoutPaddingMultiplier)
    }

    // Row and button heights: one line of normal text plus vertical padding.
    readonly property int controlLineHeight: Math.round(fontSizeNormal * 1.45)
    readonly property int treeRowHeight: controlLineHeight + 2 * scaledPadding(4)
    readonly property int mobileControlHeight: controlLineHeight + 2 * scaledPadding(8)

    // Color palette - switches based on isDark
    readonly property color background: isDark ? "#191919" : "#ffffff"
    readonly property color surface: isDark ? "#202020" : "#f7f7f7"
    readonly property color surfaceHover: isDark ? "#2d2d2d" : "#ebebeb"
    readonly property color surfaceActive: isDark ? "#373737" : "#e0e0e0"
    readonly property color border: isDark ? "#373737" : "#e0e0e0"
    readonly property color borderLight: isDark ? "#2d2d2d" : "#ebebeb"
    
    readonly property color text: isDark ? "#e6e6e6" : "#1a1a1a"
    readonly property color textSecondary: isDark ? "#9b9b9b" : "#666666"
    readonly property color textMuted: isDark ? "#6b6b6b" : "#999999"
    readonly property color textPlaceholder: isDark ? "#505050" : "#b0b0b0"
    
    readonly property color accent: "#2383e2"
    readonly property color accentHover: "#0077db"
    readonly property color accentLight: "#2383e220"
    readonly property color remoteCursor: isDark ? "#ff5ca8" : "#b0005c"
    
    readonly property color success: "#2ea043"
    readonly property color warning: "#e69c00"
    readonly property color danger: "#da3633"
    
    readonly property color codeBackground: isDark ? "#161616" : "#f5f5f5"
    readonly property color codeBorder: isDark ? "#303030" : "#ddd"
    // Token colours of code cells (CodeHighlighter), readable on codeBackground.
    readonly property color codeComment: isDark ? "#7f8a96" : "#6a737d"
    readonly property color codeString: isDark ? "#8bc58b" : "#22863a"
    readonly property color codeNumber: isDark ? "#e0a96d" : "#b35900"
    readonly property color codeKeyword: isDark ? "#c792ea" : "#8250df"
    readonly property color codeConstant: isDark ? "#6cb6ff" : "#0550ae"
    readonly property var codeSyntaxColors: ({
        "comment": codeComment, "string": codeString, "number": codeNumber, "keyword": codeKeyword,
        "constant": codeConstant, "punctuation": codeKeyword
    })
    
    // Typography
    // font.family takes a single name; a "Inter, SF Pro Text" string would be read as one missing family.
    // The first installed family is used, else the system font.
    readonly property var fontFamilies: ["Inter", "SF Pro Text"]
    readonly property var monoFontFamilies: ["JetBrains Mono", "SF Mono", "Menlo", "Consolas"]
    readonly property string fontFamily: FontUtils.resolveFamily(fontFamilies)
    readonly property string monoFontFamily: FontUtils.resolveFamily(monoFontFamilies, true)
    
    readonly property int fontSizeSmall: Math.round(12 * fontMultiplier)
    readonly property int fontSizeNormal: Math.round(14 * fontMultiplier)
    readonly property int fontSizeLarge: Math.round(16 * fontMultiplier)
    readonly property int fontSizeXLarge: Math.round(20 * fontMultiplier)
    readonly property int fontSizeH1: Math.round(30 * fontMultiplier)
    readonly property int fontSizeH2: Math.round(24 * fontMultiplier)
    readonly property int fontSizeH3: Math.round(20 * fontMultiplier)
    
    // Spacing
    readonly property int spacingTiny: Math.round(4 * fontMultiplier)
    readonly property int spacingSmall: Math.round(8 * fontMultiplier)
    readonly property int spacingMedium: Math.round(12 * fontMultiplier)
    readonly property int spacingLarge: Math.round(16 * fontMultiplier)
    readonly property int spacingXLarge: Math.round(24 * fontMultiplier)
    readonly property int spacingXXLarge: Math.round(32 * fontMultiplier)
    
    // Border radius
    readonly property int radiusSmall: 4
    readonly property int radiusMedium: 6
    readonly property int radiusLarge: 8
    
    // Shadows
    readonly property string shadowSmall: isDark ? "0 1px 2px rgba(0,0,0,0.3)" : "0 1px 2px rgba(0,0,0,0.1)"
    readonly property string shadowMedium: isDark ? "0 4px 12px rgba(0,0,0,0.4)" : "0 4px 12px rgba(0,0,0,0.15)"
    readonly property string shadowLarge: isDark ? "0 8px 24px rgba(0,0,0,0.5)" : "0 8px 24px rgba(0,0,0,0.2)"
    
    // Layout
    readonly property int sidebarWidth: 240
    readonly property int sidebarCollapsedWidth: 48
    readonly property int editorMaxWidth: 720
    readonly property int blockIndent: 24
    
    // Animation
    readonly property int animationFast: 100
    readonly property int animationNormal: 200
    readonly property int animationSlow: 300
}
