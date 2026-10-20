import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

SettingsPage {
    id: page

    function focusFirstControl() {
        if (!autoHidePageTreeSwitch || !autoHidePageTreeSwitch.visible || !autoHidePageTreeSwitch.enabled) return false
        autoHidePageTreeSwitch.forceActiveFocus()
        return true
    }

    SettingsSection {
        title: "Display"

        SettingsRow {
            label: "Autohide page tree when unfocused"

            SettingsSwitch {
                id: autoHidePageTreeSwitch
                objectName: "autoHidePageTreeSwitch"
                checked: GeneralPreferences.autoHidePageTree
                onToggled: GeneralPreferences.autoHidePageTree = checked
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
            label: "Number ordering in titles"

            SettingsComboBox {
                id: pageTreeNumericTitleSortCombo
                objectName: "pageTreeNumericTitleSortCombo"
                width: parent.width
                model: ["Digit by digit (10 before 9)", "Whole number (9 before 10)"]
                currentIndex: GeneralPreferences.pageTreeNumericTitleSort ? 1 : 0

                onActivated: GeneralPreferences.pageTreeNumericTitleSort = currentIndex === 1
            }
        }

        SettingsRow {
            label: "Show shared pages at top"

            SettingsSwitch {
                id: pageTreeSharedPagesFirstSwitch
                objectName: "pageTreeSharedPagesFirstSwitch"
                checked: GeneralPreferences.pageTreeSharedPagesFirst
                onToggled: GeneralPreferences.pageTreeSharedPagesFirst = checked
            }
        }
    }

    SettingsSection {
        title: "Behavior"

        SettingsRow {
            label: "Jump to new page on creation"

            SettingsSwitch {
                id: jumpToNewPageSwitch
                checked: GeneralPreferences.jumpToNewPageOnCreate
                onToggled: GeneralPreferences.jumpToNewPageOnCreate = checked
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
    }

    SettingsSection {
        title: "Type-to-search"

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
    }
}
