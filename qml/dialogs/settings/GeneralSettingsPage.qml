import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import zinc

SettingsPage {
    id: page
    property FileDialog dictionaryDialog: FileDialog {
        title: "Add spelling dictionary"
        currentFolder: SpellChecker.dictionaryFolder
        nameFilters: ["Spelling dictionary (*.aff)"]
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
                    title: prefix + (p.title || "Untitled")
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
        title: "Appearance"

        SettingsRow {
            label: "Theme"
            SettingsComboBox {
                id: themeCombo
                width: parent.width
                model: ["Dark", "Light", "System"]
                currentIndex: ThemeManager.currentMode

                onCurrentIndexChanged: ThemeManager.setMode(currentIndex)
            }
        }

        SettingsRow {
            label: "Layout Size"
            SettingsComboBox {
                id: fontCombo
                width: parent.width
                model: ["Extra Small", "Small", "Medium", "Large", "Extra Large"]
                readonly property var scales: [ThemeManager.FontScale.ExtraSmall, ThemeManager.FontScale.Small, ThemeManager.FontScale.Medium, ThemeManager.FontScale.Large, ThemeManager.FontScale.ExtraLarge]
                currentIndex: scales.indexOf(ThemeManager.fontSizeScale)

                onActivated: ThemeManager.setFontScale(scales[currentIndex])
            }
        }
    }

    SettingsSection {
        title: "Spelling"
        visible: Qt.platform.os !== "android" && Qt.platform.os !== "ios"

        SettingsRow {
            label: "Check spelling"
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
                text: "Dictionary"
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
                text: "Add dictionary…"
                onClicked: {
                    dictionaryDialog.currentFolder = SpellChecker.dictionaryFolder
                    dictionaryDialog.open()
                }
            }
        }

        Text {
            Layout.fillWidth: true
            text: "Add an .aff file and its matching .dic file from the same folder."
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
        title: "Navigation"

        SettingsRow {
            label: "Autohide page tree when unfocused"

            SettingsSwitch {
                objectName: "autoHidePageTreeSwitch"
                checked: GeneralPreferences.autoHidePageTree
                onToggled: GeneralPreferences.autoHidePageTree = checked
            }
        }

        SettingsRow {
            label: "Jump to new page on creation"

            SettingsSwitch {
                id: jumpToNewPageSwitch
                checked: GeneralPreferences.jumpToNewPageOnCreate
                onToggled: GeneralPreferences.jumpToNewPageOnCreate = checked
            }
        }

        SettingsRow {
            label: "Remember window position"

            SettingsSwitch {
                id: rememberWindowPositionSwitch
                checked: GeneralPreferences.rememberWindowPositionOnStartup
                onToggled: GeneralPreferences.rememberWindowPositionOnStartup = checked
            }
        }

        SettingsRow {
            label: "Save editor tab layout"

            SettingsSwitch {
                id: saveEditorTabLayoutSwitch
                checked: GeneralPreferences.saveEditorTabLayoutOnClose
                onToggled: GeneralPreferences.saveEditorTabLayoutOnClose = checked
            }
        }

        SettingsRow {
            label: "Page tree title display"

            SettingsComboBox {
                id: pageTreeTitleDisplayCombo
                width: parent.width
                model: ["Wrap", "Truncate with ellipses"]
                currentIndex: GeneralPreferences.pageTreeTitleDisplayMode === "truncate" ? 1 : 0

                onActivated: {
                    GeneralPreferences.pageTreeTitleDisplayMode = currentIndex === 1 ? "truncate" : "wrap"
                }
            }
        }

        SettingsRow {
            label: "Page tree left click"

            SettingsComboBox {
                id: pageTreeLeftClickFocusCombo
                width: parent.width
                model: ["Focus editor", "Focus page tree"]
                currentIndex: GeneralPreferences.pageTreeLeftClickFocusBehavior === "tree" ? 1 : 0

                onActivated: {
                    GeneralPreferences.pageTreeLeftClickFocusBehavior = currentIndex === 1 ? "tree" : "editor"
                }
            }
        }

        SettingsRow {
            label: "Breadcrumb alignment"

            SettingsComboBox {
                id: breadcrumbAlignmentCombo
                width: parent.width
                model: ["Left", "Right"]
                currentIndex: GeneralPreferences.breadcrumbAlignment === "right" ? 1 : 0

                onActivated: {
                    GeneralPreferences.breadcrumbAlignment = currentIndex === 1 ? "right" : "left"
                }
            }
        }

        SettingsRow {
            label: "Search collapsed pages"

            SettingsSwitch {
                objectName: "pageTreeSearchCollapsedSwitch"
                checked: GeneralPreferences.pageTreeTypeaheadSearchCollapsed
                onToggled: GeneralPreferences.pageTreeTypeaheadSearchCollapsed = checked
            }
        }

        SettingsRow {
            label: "Page search timeout"

            SpinBox {
                id: pageTreeTypeaheadTimeoutSpinBox
                from: 100
                to: 5000
                stepSize: 100
                value: GeneralPreferences.pageTreeTypeaheadTimeoutMs
                editable: true

                validator: IntValidator {
                    bottom: pageTreeTypeaheadTimeoutSpinBox.from
                    top: pageTreeTypeaheadTimeoutSpinBox.to
                }

                textFromValue: function(value) {
                    return value + " ms"
                }

                valueFromText: function(text) {
                    const parsed = parseInt(text, 10)
                    if (isNaN(parsed)) return GeneralPreferences.pageTreeTypeaheadTimeoutMs
                    return Math.max(pageTreeTypeaheadTimeoutSpinBox.from,
                                    Math.min(pageTreeTypeaheadTimeoutSpinBox.to, parsed))
                }

                onValueModified: {
                    if (GeneralPreferences.pageTreeTypeaheadTimeoutMs !== value) {
                        GeneralPreferences.pageTreeTypeaheadTimeoutMs = value
                    }
                }
            }
        }

        SettingsRow {
            label: "View history depth"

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
        title: "Startup"

        SettingsRow {
            label: "Open on launch"
            SettingsComboBox {
                id: startupModeCombo
                width: parent.width
                model: ["Last viewed page", "Always open a page"]
                Component.onCompleted: {
                    startupModeCombo.currentIndex = DataStore ? DataStore.startupPageMode() : 0
                }

                onActivated: {
                    if (DataStore) DataStore.setStartupPageMode(currentIndex)
                }
            }
        }

        SettingsRow {
            visible: startupModeCombo.currentIndex === 1
            label: "Page"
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
        title: "Logging"

        SettingsRow {
            label: "Enable logging"

            SettingsSwitch {
                id: loggingEnabledSwitch
                checked: GeneralPreferences.loggingEnabled
                onToggled: GeneralPreferences.loggingEnabled = checked
            }
        }

        SettingsRow {
            label: "Log size"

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
                    return value + " MB"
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
                text: "Log location"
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
