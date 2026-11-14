import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import zinc
import "../../components/Placeholders.js" as Placeholders
import "../../components/MobileBack.js" as MobileBack

SettingsPage {
    id: page
    property FileDialog dictionaryDialog: FileDialog {
        title: qsTr("Add spelling dictionary")
        currentFolder: SpellChecker.dictionaryFolder
        nameFilters: [qsTr("Spelling dictionary (*.aff)")]
        onAccepted: dictionaryError.text = SpellChecker.importDictionary(selectedFile)
    }
    property ListModel startupPagesModel: ListModel {}

    function focusFirstControl() {
        if (!themeCombo || !themeCombo.visible || !themeCombo.enabled) {
            console.log("GeneralSettingsPage focus: themeCombo unavailable visible=",
                        themeCombo ? themeCombo.visible : "n/a",
                        "enabled=", themeCombo ? themeCombo.enabled : "n/a")
            return false
        }
        console.log("GeneralSettingsPage focus: focusing themeCombo")
        themeCombo.forceActiveFocus()
        return true
    }

    function refreshStartupPages() {
        startupPagesModel.clear()
        const pages = DataStore ? DataStore.getAllPages() : []
        for (let i = 0; i < pages.length; i++) {
            const p = pages[i] || {}
            const depth = p.depth || 0
            let prefix = ""
            for (let d = 0; d < depth; d++) prefix += "  "
            if (p.pageId) {
                startupPagesModel.append({
                    pageId: p.pageId,
                    title: prefix + Placeholders.pageTitle(p.title)
                })
            }
        }

        const fixedId = DataStore ? DataStore.startupFixedPageId() : ""
        if (!fixedId || fixedId === "") return
        if (!startupPageCombo) return
        for (let i = 0; i < startupPagesModel.count; i++) {
            if (startupPagesModel.get(i).pageId === fixedId) {
                startupPageCombo.currentIndex = i
                break
            }
        }
    }

    Component.onCompleted: {
        refreshStartupPages()
        SpellChecker.refreshDictionaries()
    }

    property Connections dataStoreConnections: Connections {
        target: DataStore
        function onPagesChanged() {
            page.refreshStartupPages()
        }
    }

    SettingsSection {
        title: qsTr("Appearance")

        SettingsRow {
            label: qsTr("Theme")
            SettingsComboBox {
                id: themeCombo
                width: parent.width
                model: [qsTr("Dark"), qsTr("Light"), qsTr("System")]
                currentIndex: ThemeManager.currentMode

                onCurrentIndexChanged: ThemeManager.setMode(currentIndex)
            }
        }

        SettingsRow {
            label: qsTr("Language")
            SettingsComboBox {
                id: languageCombo
                objectName: "languageCombo"
                width: parent.width
                textRole: "name"
                valueRole: "code"
                model: [{ code: "system", name: qsTr("System default") }].concat(LocaleManager.availableLanguages)
                currentIndex: count > 0 ? indexOfValue(GeneralPreferences.uiLanguage) : -1

                onActivated: LocaleManager.setLanguage(currentValue)
            }
        }

        SettingsRow {
            label: qsTr("Layout Size")
            SettingsComboBox {
                id: fontCombo
                width: parent.width
                model: [qsTr("Extra Small"), qsTr("Small"), qsTr("Medium"), qsTr("Large"), qsTr("Extra Large")]
                readonly property var scales: [ThemeManager.FontScale.ExtraSmall, ThemeManager.FontScale.Small, ThemeManager.FontScale.Medium, ThemeManager.FontScale.Large, ThemeManager.FontScale.ExtraLarge]
                currentIndex: scales.indexOf(ThemeManager.fontSizeScale)

                onActivated: ThemeManager.setFontScale(scales[currentIndex])
            }
        }

        SettingsRow {
            label: qsTr("Layout Padding")
            SettingsComboBox {
                objectName: "layoutPaddingCombo"
                width: parent.width
                model: [qsTr("Compact"), qsTr("Normal"), qsTr("Wide")]
                readonly property var paddings: [ThemeManager.LayoutPadding.Compact, ThemeManager.LayoutPadding.Normal, ThemeManager.LayoutPadding.Wide]
                currentIndex: paddings.indexOf(ThemeManager.layoutPadding)

                onActivated: ThemeManager.setLayoutPadding(paddings[currentIndex])
            }
        }
    }

    SettingsSection {
        title: qsTr("Spelling")
        available: PlatformInfo.os !== "android" && PlatformInfo.os !== "ios"

        SettingsRow {
            label: qsTr("Check spelling")
            SettingsSwitch {
                objectName: "spellCheckSwitch"
                checked: GeneralPreferences.spellCheckEnabled
                onToggled: GeneralPreferences.spellCheckEnabled = checked
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Text {
                text: qsTr("Dictionary")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                height: 36
                verticalAlignment: Text.AlignVCenter
            }

            SettingsComboBox {
                id: dictionaryCombo
                objectName: "spellCheckDictionaryCombo"
                width: Math.min(220, parent.width)
                model: SpellChecker.dictionaries
                textRole: "name"
                valueRole: "id"
                currentIndex: {
                    const dictionary = SpellChecker.currentDictionary
                    return count > 0 ? indexOfValue(dictionary) : -1
                }
                onActivated: SpellChecker.currentDictionary = currentValue
            }

            SettingsButton {
                objectName: "addDictionaryButton"
                text: qsTr("Add dictionary…")
                onClicked: {
                    dictionaryDialog.currentFolder = SpellChecker.dictionaryFolder
                    dictionaryDialog.open()
                }
            }
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Add an .aff file and its matching .dic file from the same folder.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        Text {
            id: dictionaryError
            objectName: "dictionaryImportError"
            Layout.fillWidth: true
            visible: text.length > 0
            color: ThemeManager.danger
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("Navigation")

        SettingsRow {
            label: qsTr("Remember window position")

            SettingsSwitch {
                id: rememberWindowPositionSwitch
                checked: GeneralPreferences.rememberWindowPositionOnStartup
                onToggled: GeneralPreferences.rememberWindowPositionOnStartup = checked
            }
        }

        SettingsRow {
            label: qsTr("Save editor tab layout")

            SettingsSwitch {
                id: saveEditorTabLayoutSwitch
                checked: GeneralPreferences.saveEditorTabLayoutOnClose
                onToggled: GeneralPreferences.saveEditorTabLayoutOnClose = checked
            }
        }

        SettingsRow {
            // Only Android has a back button that can close the app.
            available: PlatformInfo.os === "android"
            label: qsTr("Back button on page tree")

            SettingsComboBox {
                objectName: "mobileBackAtPageTreeCombo"
                width: parent.width
                // Same order as MobileBack.modes.
                model: [qsTr("Ask before closing"), qsTr("Close the app"), qsTr("Do nothing")]
                currentIndex: MobileBack.modes.indexOf(GeneralPreferences.mobileBackAtPageTree)

                onActivated: GeneralPreferences.mobileBackAtPageTree = MobileBack.modes[currentIndex]
            }
        }

        SettingsRow {
            label: qsTr("Breadcrumb alignment")

            SettingsComboBox {
                id: breadcrumbAlignmentCombo
                width: parent.width
                model: [qsTr("Left"), qsTr("Right")]
                currentIndex: GeneralPreferences.breadcrumbAlignment === "right" ? 1 : 0

                onActivated: {
                    GeneralPreferences.breadcrumbAlignment = currentIndex === 1 ? "right" : "left"
                }
            }
        }

        SettingsRow {
            label: qsTr("View history depth")

            SpinBox {
                id: viewHistoryDepthSpinBox
                from: 1
                to: 200
                value: GeneralPreferences.viewHistoryDepth
                editable: true

                validator: IntValidator {
                    bottom: viewHistoryDepthSpinBox.from
                    top: viewHistoryDepthSpinBox.to
                }

                valueFromText: function(text) {
                    const parsed = parseInt(text, 10)
                    if (isNaN(parsed)) return GeneralPreferences.viewHistoryDepth
                    return Math.max(viewHistoryDepthSpinBox.from, Math.min(viewHistoryDepthSpinBox.to, parsed))
                }

                onValueModified: {
                    if (GeneralPreferences.viewHistoryDepth !== value) {
                        GeneralPreferences.viewHistoryDepth = value
                    }
                }
            }
        }
    }

    SettingsSection {
        title: qsTr("Startup")

        SettingsRow {
            label: qsTr("Open on launch")
            SettingsComboBox {
                id: startupModeCombo
                width: parent.width
                model: [qsTr("Last viewed page"), qsTr("Always open a page")]
                Component.onCompleted: {
                    startupModeCombo.currentIndex = DataStore ? DataStore.startupPageMode() : 0
                }

                onActivated: {
                    if (DataStore) DataStore.setStartupPageMode(currentIndex)
                }
            }
        }

        SettingsRow {
            available: startupModeCombo.currentIndex === 1
            label: qsTr("Page")
            SettingsComboBox {
                id: startupPageCombo
                width: parent.width
                model: startupPagesModel
                textRole: "title"
                valueRole: "pageId"

                Component.onCompleted: {
                    const fixedId = DataStore ? DataStore.startupFixedPageId() : ""
                    for (let i = 0; i < startupPagesModel.count; i++) {
                        if (startupPagesModel.get(i).pageId === fixedId) {
                            startupPageCombo.currentIndex = i
                            break
                        }
                    }
                }

                onActivated: {
                    if (DataStore) DataStore.setStartupFixedPageId(currentValue)
                }
            }
        }
    }

    SettingsSection {
        title: qsTr("Journal")

        SettingsRow {
            label: qsTr("Day page location")
            controlWidth: 280

            TextField {
                id: journalPathField
                objectName: "journalPathField"
                width: parent.width
                selectByMouse: true
                text: DataStore ? DataStore.journalPathPattern() : ""
                placeholderText: DataStore ? DataStore.defaultJournalPathPattern() : ""
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeNormal
                onEditingFinished: {
                    if (!DataStore) return
                    DataStore.setJournalPathPattern(text)
                    text = DataStore.journalPathPattern()
                }

                background: Rectangle {
                    implicitHeight: 36
                    color: ThemeManager.background
                    border.width: 1
                    border.color: journalPathField.activeFocus ? ThemeManager.accent : ThemeManager.border
                    radius: ThemeManager.radiusSmall
                }
            }
        }

        Text {
            objectName: "journalPathPreview"
            Layout.fillWidth: true
            //: %1 is where today's journal page goes, e.g. "Journal › 2026 › 2026 Week 44 › 2026-10-29"
            text: qsTr("Today: %1").arg(DataStore
                ? DataStore.journalPathTitles(journalPathField.text, Qt.formatDate(new Date(), "yyyy-MM-dd")).join(" › ") // i18n-ignore: ISO date
                : "")
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Pages separated by /. Dates use template macros: %wyear and %w for the ISO week, %yyyy, %mm, %mmmm, %dd and %date. Calendars, date links and the Today button use this location.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("Logging")

        SettingsRow {
            label: qsTr("Enable logging")

            SettingsSwitch {
                id: loggingEnabledSwitch
                checked: GeneralPreferences.loggingEnabled
                onToggled: GeneralPreferences.loggingEnabled = checked
            }
        }

        SettingsRow {
            label: qsTr("Log size")

            SpinBox {
                id: logSizeSpinBox
                from: 1
                to: 100
                value: GeneralPreferences.logSizeMb
                editable: true
                enabled: GeneralPreferences.loggingEnabled

                validator: IntValidator {
                    bottom: logSizeSpinBox.from
                    top: logSizeSpinBox.to
                }

                textFromValue: function(value) {
                    return qsTr("%1 MB").arg(value)
                }

                valueFromText: function(text) {
                    const parsed = parseInt(text, 10)
                    if (isNaN(parsed))
                        return GeneralPreferences.logSizeMb
                    return Math.max(logSizeSpinBox.from, Math.min(logSizeSpinBox.to, parsed))
                }

                onValueModified: {
                    if (GeneralPreferences.logSizeMb !== value)
                        GeneralPreferences.logSizeMb = value
                }
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Text {
                text: qsTr("Log location")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal
            }

            Text {
                width: Math.max(0, page.width - 180)
                text: GeneralPreferences.logLocation
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.WrapAnywhere
            }
        }
    }
}
