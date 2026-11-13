import QtQuick
import QtQuick.Controls
import zinc

Menu {
    id: root
    title: qsTr("Spelling")
    property var textControl: null
    property var word: ({})
    readonly property bool spellCheckEnabled: GeneralPreferences.spellCheckEnabled
        && PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"
    readonly property bool misspelled: {
        const dictionary = SpellChecker.currentDictionary
        const personalWords = SpellChecker.personalWords
        return spellCheckEnabled && !!word.text && SpellChecker.check(word.text).length > 0
    }
    readonly property var suggestions: {
        const dictionary = SpellChecker.currentDictionary
        const personalWords = SpellChecker.personalWords
        return spellCheckEnabled && word.text ? SpellChecker.suggestions(word.text) : []
    }
    enabled: spellCheckEnabled && textControl && !textControl.readOnly && misspelled

    palette.window: ThemeManager.surface
    palette.base: ThemeManager.surface
    palette.windowText: ThemeManager.text
    palette.text: ThemeManager.text
    palette.buttonText: ThemeManager.text
    palette.highlight: ThemeManager.surfaceHover
    palette.highlightedText: ThemeManager.text

    function prepare(control, position) {
        textControl = control
        word = spellCheckEnabled && control ? SpellChecker.wordAt(control.text, position) : ({})
    }

    function replaceWord(replacement) {
        if (!enabled || !textControl) return false
        if (!SpellChecker.replace(textControl.textDocument, word, replacement)) return false
        textControl.forceActiveFocus()
        textControl.cursorPosition = word.start + replacement.length
        return true
    }

    MenuSeparator { visible: root.suggestions.length > 0 }

    MenuItem {
        objectName: "addWordToDictionaryAction"
        text: qsTr("Add to dictionary")
        enabled: root.enabled
        onTriggered: {
            if (SpellChecker.addWord(root.word.text) && root.textControl)
                root.textControl.forceActiveFocus()
        }
    }

    Instantiator {
        model: root.suggestions
        delegate: MenuItem {
            required property string modelData
            text: modelData
            onTriggered: root.replaceWord(modelData)
        }
        onObjectAdded: function(index, object) { root.insertItem(index, object) }
        onObjectRemoved: function(index, object) { root.removeItem(object) }
    }
}
