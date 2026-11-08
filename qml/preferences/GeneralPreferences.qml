pragma Singleton
import QtQuick
import QtCore
import zinc
import "../components/MobileBack.js" as MobileBack

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    property bool spellCheckEnabled: true
    // "system" (default) or a language code. LocaleManager stores it (General/uiLanguage) because
    // C++ reads it before QML loads; change it with LocaleManager.setLanguage().
    readonly property string uiLanguage: LocaleManager.preference

    // When a page is created (new page / new child page), jump to it or stay on the current page.
    property bool jumpToNewPageOnCreate: true
    // If enabled on desktop, restore the previous window position on launch.
    property bool rememberWindowPositionOnStartup: true
    // If enabled, save open editor tabs/windows when the app closes and restore them on launch.
    property bool saveEditorTabLayoutOnClose: false
    // Future settings toggle: page-tree keyboard typeahead title matching mode.
    property bool pageTreeTypeaheadCaseSensitive: false
    property bool autoHidePageTree: false
    property bool pageTreeTypeaheadSearchCollapsed: true
    // Delay before the page-tree keyboard typeahead query resets.
    property int pageTreeTypeaheadTimeoutMs: 700
    // "wrap" (default) or "truncate"
    property string pageTreeTitleDisplayMode: "wrap"
    // "editor" (default) or "tree"
    property string pageTreeLeftClickFocusBehavior: "editor"
    // If enabled, page titles order numbers by value (9 before 42) instead of digit by digit.
    property bool pageTreeNumericTitleSort: false
    // If enabled (default), the "Shared" section is listed above local pages in the page tree.
    property bool pageTreeSharedPagesFirst: true
    // "left" (default) or "right"
    property string breadcrumbAlignment: "left"
    // If disabled, the application does not write diagnostic log messages.
    property bool loggingEnabled: true
    // Maximum retained log size in megabytes.
    property int logSizeMb: 5
    // Developer console log viewer tails recent lines by default.
    property bool developerConsoleReadWholeLogFile: false
    // Number of recent lines to read when the developer console is in tail mode.
    property int developerConsoleLogTailLineCount: 500
    // Max number of page ids retained in each view-history stack.
    property int viewHistoryDepth: 50
    // Android back button on the mobile page tree: "ask" (default), "close" or "ignore" (MobileBack.js).
    property string mobileBackAtPageTree: "ask"
    property string logLocation: {
        const base = StandardPaths.writableLocation(StandardPaths.AppLocalDataLocation)
        return base === "" ? "" : base + "/logs/zinc.log"
    }

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "General"
            property bool spellCheckEnabled: true
            property bool jumpToNewPageOnCreate: true
            property bool rememberWindowPositionOnStartup: true
            property bool saveEditorTabLayoutOnClose: false
            property bool pageTreeTypeaheadCaseSensitive: false
            property bool autoHidePageTree: false
            property bool pageTreeTypeaheadSearchCollapsed: true
            property int pageTreeTypeaheadTimeoutMs: 700
            property string pageTreeTitleDisplayMode: "wrap"
            property string pageTreeLeftClickFocusBehavior: "editor"
            property bool pageTreeNumericTitleSort: false
            property bool pageTreeSharedPagesFirst: true
            property string breadcrumbAlignment: "left"
            property bool loggingEnabled: true
            property int logSizeMb: 5
            property bool developerConsoleReadWholeLogFile: false
            property int developerConsoleLogTailLineCount: 500
            property int viewHistoryDepth: 50
            property string mobileBackAtPageTree: "ask"
        }

        onLoaded: {
            if (item) {
                root.spellCheckEnabled = item.spellCheckEnabled
                root.jumpToNewPageOnCreate = item.jumpToNewPageOnCreate
                root.rememberWindowPositionOnStartup = item.rememberWindowPositionOnStartup
                root.saveEditorTabLayoutOnClose = item.saveEditorTabLayoutOnClose
                root.pageTreeTypeaheadCaseSensitive = item.pageTreeTypeaheadCaseSensitive
                root.autoHidePageTree = item.autoHidePageTree
                root.pageTreeTypeaheadSearchCollapsed = item.pageTreeTypeaheadSearchCollapsed
                root.pageTreeTypeaheadTimeoutMs = Math.max(100, item.pageTreeTypeaheadTimeoutMs || 700)
                root.pageTreeTitleDisplayMode = item.pageTreeTitleDisplayMode === "truncate" ? "truncate" : "wrap"
                root.pageTreeLeftClickFocusBehavior = item.pageTreeLeftClickFocusBehavior === "tree" ? "tree" : "editor"
                root.pageTreeNumericTitleSort = item.pageTreeNumericTitleSort
                root.pageTreeSharedPagesFirst = item.pageTreeSharedPagesFirst
                root.breadcrumbAlignment = item.breadcrumbAlignment === "right" ? "right" : "left"
                root.loggingEnabled = item.loggingEnabled
                root.logSizeMb = item.logSizeMb
                root.developerConsoleReadWholeLogFile = item.developerConsoleReadWholeLogFile
                root.developerConsoleLogTailLineCount = Math.max(1, item.developerConsoleLogTailLineCount || 500)
                root.viewHistoryDepth = Math.max(1, item.viewHistoryDepth || 50)
                root.mobileBackAtPageTree = MobileBack.normalizeMode(item.mobileBackAtPageTree)
            }
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onSpellCheckEnabledChanged() {
            if (root.spellCheckEnabled !== settingsLoader.item.spellCheckEnabled)
                root.spellCheckEnabled = settingsLoader.item.spellCheckEnabled
        }

        function onJumpToNewPageOnCreateChanged() {
            if (root.jumpToNewPageOnCreate !== settingsLoader.item.jumpToNewPageOnCreate) {
                root.jumpToNewPageOnCreate = settingsLoader.item.jumpToNewPageOnCreate
            }
        }

        function onRememberWindowPositionOnStartupChanged() {
            if (root.rememberWindowPositionOnStartup !== settingsLoader.item.rememberWindowPositionOnStartup) {
                root.rememberWindowPositionOnStartup = settingsLoader.item.rememberWindowPositionOnStartup
            }
        }

        function onSaveEditorTabLayoutOnCloseChanged() {
            if (root.saveEditorTabLayoutOnClose !== settingsLoader.item.saveEditorTabLayoutOnClose) {
                root.saveEditorTabLayoutOnClose = settingsLoader.item.saveEditorTabLayoutOnClose
            }
        }

        function onAutoHidePageTreeChanged() {
            if (root.autoHidePageTree !== settingsLoader.item.autoHidePageTree) {
                root.autoHidePageTree = settingsLoader.item.autoHidePageTree
            }
        }

        function onPageTreeTypeaheadSearchCollapsedChanged() {
            if (root.pageTreeTypeaheadSearchCollapsed !== settingsLoader.item.pageTreeTypeaheadSearchCollapsed) {
                root.pageTreeTypeaheadSearchCollapsed = settingsLoader.item.pageTreeTypeaheadSearchCollapsed
            }
        }

        function onPageTreeTypeaheadCaseSensitiveChanged() {
            if (root.pageTreeTypeaheadCaseSensitive !== settingsLoader.item.pageTreeTypeaheadCaseSensitive) {
                root.pageTreeTypeaheadCaseSensitive = settingsLoader.item.pageTreeTypeaheadCaseSensitive
            }
        }

        function onPageTreeTypeaheadTimeoutMsChanged() {
            const normalized = Math.max(100, settingsLoader.item.pageTreeTypeaheadTimeoutMs || 700)
            if (root.pageTreeTypeaheadTimeoutMs !== normalized) {
                root.pageTreeTypeaheadTimeoutMs = normalized
            }
        }

        function onPageTreeTitleDisplayModeChanged() {
            const normalized = settingsLoader.item.pageTreeTitleDisplayMode === "truncate" ? "truncate" : "wrap"
            if (root.pageTreeTitleDisplayMode !== normalized) {
                root.pageTreeTitleDisplayMode = normalized
            }
        }

        function onPageTreeLeftClickFocusBehaviorChanged() {
            const normalized = settingsLoader.item.pageTreeLeftClickFocusBehavior === "tree" ? "tree" : "editor"
            if (root.pageTreeLeftClickFocusBehavior !== normalized) {
                root.pageTreeLeftClickFocusBehavior = normalized
            }
        }

        function onPageTreeNumericTitleSortChanged() {
            if (root.pageTreeNumericTitleSort !== settingsLoader.item.pageTreeNumericTitleSort) {
                root.pageTreeNumericTitleSort = settingsLoader.item.pageTreeNumericTitleSort
            }
        }

        function onPageTreeSharedPagesFirstChanged() {
            if (root.pageTreeSharedPagesFirst !== settingsLoader.item.pageTreeSharedPagesFirst) {
                root.pageTreeSharedPagesFirst = settingsLoader.item.pageTreeSharedPagesFirst
            }
        }

        function onBreadcrumbAlignmentChanged() {
            const normalized = settingsLoader.item.breadcrumbAlignment === "right" ? "right" : "left"
            if (root.breadcrumbAlignment !== normalized) {
                root.breadcrumbAlignment = normalized
            }
        }

        function onLoggingEnabledChanged() {
            if (root.loggingEnabled !== settingsLoader.item.loggingEnabled) {
                root.loggingEnabled = settingsLoader.item.loggingEnabled
            }
        }

        function onLogSizeMbChanged() {
            if (root.logSizeMb !== settingsLoader.item.logSizeMb) {
                root.logSizeMb = settingsLoader.item.logSizeMb
            }
        }

        function onDeveloperConsoleReadWholeLogFileChanged() {
            if (root.developerConsoleReadWholeLogFile !== settingsLoader.item.developerConsoleReadWholeLogFile) {
                root.developerConsoleReadWholeLogFile = settingsLoader.item.developerConsoleReadWholeLogFile
            }
        }

        function onDeveloperConsoleLogTailLineCountChanged() {
            const normalized = Math.max(1, settingsLoader.item.developerConsoleLogTailLineCount || 500)
            if (root.developerConsoleLogTailLineCount !== normalized) {
                root.developerConsoleLogTailLineCount = normalized
            }
        }

        function onViewHistoryDepthChanged() {
            const normalized = Math.max(1, settingsLoader.item.viewHistoryDepth || 50)
            if (root.viewHistoryDepth !== normalized) {
                root.viewHistoryDepth = normalized
            }
        }

        function onMobileBackAtPageTreeChanged() {
            const normalized = MobileBack.normalizeMode(settingsLoader.item.mobileBackAtPageTree)
            if (root.mobileBackAtPageTree !== normalized) {
                root.mobileBackAtPageTree = normalized
            }
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onSpellCheckEnabledChanged() {
            if (settingsLoader.item && settingsLoader.item.spellCheckEnabled !== root.spellCheckEnabled)
                settingsLoader.item.spellCheckEnabled = root.spellCheckEnabled
        }

        function onJumpToNewPageOnCreateChanged() {
            if (settingsLoader.item && settingsLoader.item.jumpToNewPageOnCreate !== root.jumpToNewPageOnCreate) {
                settingsLoader.item.jumpToNewPageOnCreate = root.jumpToNewPageOnCreate
            }
        }

        function onRememberWindowPositionOnStartupChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.rememberWindowPositionOnStartup !== root.rememberWindowPositionOnStartup) {
                settingsLoader.item.rememberWindowPositionOnStartup = root.rememberWindowPositionOnStartup
            }
        }

        function onSaveEditorTabLayoutOnCloseChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.saveEditorTabLayoutOnClose !== root.saveEditorTabLayoutOnClose) {
                settingsLoader.item.saveEditorTabLayoutOnClose = root.saveEditorTabLayoutOnClose
            }
        }

        function onAutoHidePageTreeChanged() {
            if (settingsLoader.item && settingsLoader.item.autoHidePageTree !== root.autoHidePageTree) {
                settingsLoader.item.autoHidePageTree = root.autoHidePageTree
            }
        }

        function onPageTreeTypeaheadSearchCollapsedChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.pageTreeTypeaheadSearchCollapsed !== root.pageTreeTypeaheadSearchCollapsed) {
                settingsLoader.item.pageTreeTypeaheadSearchCollapsed = root.pageTreeTypeaheadSearchCollapsed
            }
        }

        function onPageTreeTypeaheadCaseSensitiveChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.pageTreeTypeaheadCaseSensitive !== root.pageTreeTypeaheadCaseSensitive) {
                settingsLoader.item.pageTreeTypeaheadCaseSensitive = root.pageTreeTypeaheadCaseSensitive
            }
        }

        function onPageTreeTypeaheadTimeoutMsChanged() {
            if (settingsLoader.item && settingsLoader.item.pageTreeTypeaheadTimeoutMs !== root.pageTreeTypeaheadTimeoutMs) {
                settingsLoader.item.pageTreeTypeaheadTimeoutMs = Math.max(100, root.pageTreeTypeaheadTimeoutMs || 700)
            }
        }

        function onPageTreeTitleDisplayModeChanged() {
            if (!settingsLoader.item) return
            const normalized = root.pageTreeTitleDisplayMode === "truncate" ? "truncate" : "wrap"
            if (settingsLoader.item.pageTreeTitleDisplayMode !== normalized) {
                settingsLoader.item.pageTreeTitleDisplayMode = normalized
            }
        }

        function onPageTreeLeftClickFocusBehaviorChanged() {
            if (!settingsLoader.item) return
            const normalized = root.pageTreeLeftClickFocusBehavior === "tree" ? "tree" : "editor"
            if (settingsLoader.item.pageTreeLeftClickFocusBehavior !== normalized) {
                settingsLoader.item.pageTreeLeftClickFocusBehavior = normalized
            }
        }

        function onPageTreeNumericTitleSortChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.pageTreeNumericTitleSort !== root.pageTreeNumericTitleSort) {
                settingsLoader.item.pageTreeNumericTitleSort = root.pageTreeNumericTitleSort
            }
        }

        function onPageTreeSharedPagesFirstChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.pageTreeSharedPagesFirst !== root.pageTreeSharedPagesFirst) {
                settingsLoader.item.pageTreeSharedPagesFirst = root.pageTreeSharedPagesFirst
            }
        }

        function onBreadcrumbAlignmentChanged() {
            if (!settingsLoader.item) return
            const normalized = root.breadcrumbAlignment === "right" ? "right" : "left"
            if (settingsLoader.item.breadcrumbAlignment !== normalized) {
                settingsLoader.item.breadcrumbAlignment = normalized
            }
        }

        function onLoggingEnabledChanged() {
            if (settingsLoader.item && settingsLoader.item.loggingEnabled !== root.loggingEnabled) {
                settingsLoader.item.loggingEnabled = root.loggingEnabled
            }
        }

        function onLogSizeMbChanged() {
            if (settingsLoader.item && settingsLoader.item.logSizeMb !== root.logSizeMb) {
                settingsLoader.item.logSizeMb = root.logSizeMb
            }
        }

        function onDeveloperConsoleReadWholeLogFileChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.developerConsoleReadWholeLogFile !== root.developerConsoleReadWholeLogFile) {
                settingsLoader.item.developerConsoleReadWholeLogFile = root.developerConsoleReadWholeLogFile
            }
        }

        function onDeveloperConsoleLogTailLineCountChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.developerConsoleLogTailLineCount !== root.developerConsoleLogTailLineCount) {
                settingsLoader.item.developerConsoleLogTailLineCount = Math.max(1, root.developerConsoleLogTailLineCount || 500)
            }
        }

        function onViewHistoryDepthChanged() {
            if (settingsLoader.item && settingsLoader.item.viewHistoryDepth !== root.viewHistoryDepth) {
                settingsLoader.item.viewHistoryDepth = Math.max(1, root.viewHistoryDepth || 50)
            }
        }

        function onMobileBackAtPageTreeChanged() {
            if (!settingsLoader.item) return
            const normalized = MobileBack.normalizeMode(root.mobileBackAtPageTree)
            if (settingsLoader.item.mobileBackAtPageTree !== normalized) {
                settingsLoader.item.mobileBackAtPageTree = normalized
            }
        }
    }
}
