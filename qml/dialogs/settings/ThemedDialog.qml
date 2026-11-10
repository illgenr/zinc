import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material as M
import zinc

// A Dialog whose palette follows ThemeManager. Controls without their own colors
// (check boxes, spin boxes, text fields, the title header, standard buttons, combo
// box popups) take these instead of the style's default light palette. Popups get
// their palette from the window, not from an enclosing dialog, so each nested
// dialog must be a ThemedDialog too.
Dialog {
    palette.window: ThemeManager.surface
    palette.windowText: ThemeManager.text
    palette.base: ThemeManager.surfaceHover
    palette.alternateBase: ThemeManager.surface
    palette.text: ThemeManager.text
    palette.button: ThemeManager.surfaceHover
    palette.buttonText: ThemeManager.text
    palette.brightText: ThemeManager.text
    palette.placeholderText: ThemeManager.textMuted
    palette.highlight: ThemeManager.accent
    palette.highlightedText: "#ffffff"
    palette.toolTipBase: ThemeManager.surface
    palette.toolTipText: ThemeManager.text
    palette.light: ThemeManager.surfaceActive
    palette.midlight: ThemeManager.surfaceHover
    palette.mid: ThemeManager.border
    palette.dark: ThemeManager.border
    palette.shadow: ThemeManager.background
    palette.disabled.text: ThemeManager.textMuted
    palette.disabled.windowText: ThemeManager.textMuted
    palette.disabled.buttonText: ThemeManager.textMuted

    // Android uses the Material style, which ignores the palette above.
    M.Material.theme: ThemeManager.isDark ? M.Material.Dark : M.Material.Light
    M.Material.foreground: ThemeManager.text
    M.Material.accent: ThemeManager.accent
}
