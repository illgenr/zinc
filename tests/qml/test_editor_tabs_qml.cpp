#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: editor tabs stay hidden until multiple tabs are open", "[qml][editor][tabs]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var editorTabs: []")));
    REQUIRE(main.contains(QStringLiteral("readonly property bool editorTabsVisible: root.editorTabs.length >= 2")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"editorTabBar\"")));
    REQUIRE(main.contains(QStringLiteral("visible: root.editorTabsVisible")));
    REQUIRE(main.contains(QStringLiteral("function openPageInNewTab(pageId)")));
    REQUIRE(main.contains(QStringLiteral("function openCurrentPageInNewTab()")));
}

TEST_CASE("QML: editor exposes open-tab shortcut and menu actions", "[qml][editor][tabs][shortcuts]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto shortcuts = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml"));
    const auto shortcutDialog = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(!shortcuts.isEmpty());
    REQUIRE(!shortcutDialog.isEmpty());

    REQUIRE(shortcuts.contains(QStringLiteral("property string openCurrentPageInNewTabShortcut: \"Ctrl+T\"")));
    REQUIRE(main.contains(QStringLiteral("sequence: ShortcutPreferences.openCurrentPageInNewTabShortcut")));
    REQUIRE(main.contains(QStringLiteral("onActivated: root.openCurrentPageInActiveWindow()")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"desktopEditorOpenTabMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"mobileEditorOpenTabMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("text: \"New tab\"")));
    REQUIRE(shortcutDialog.contains(QStringLiteral("{ key: ShortcutPreferences.openCurrentPageInNewTabShortcut, desc: \"Open current page in new tab\" }")));
}

TEST_CASE("QML: PageTree context menu can open pages in a new tab", "[qml][pagetree][tabs]") {
    const auto pageTree = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!pageTree.isEmpty());
    REQUIRE(!main.isEmpty());

    REQUIRE(pageTree.contains(QStringLiteral("signal openPageInNewTabRequested(string pageId)")));
    REQUIRE(pageTree.contains(QStringLiteral("objectName: \"pageTreeOpenInNewTabMenuItem\"")));
    REQUIRE(pageTree.contains(QStringLiteral("text: \"Open in new tab\"")));
    REQUIRE(pageTree.contains(QStringLiteral("root.openPageInNewTabRequested(pageContextMenu.targetPageId)")));
    REQUIRE(main.contains(QStringLiteral("onOpenPageInNewTabRequested: function(pageId)")));
    REQUIRE(main.contains(QStringLiteral("root.openPageInNewTab(pageId)")));
}

TEST_CASE("QML: editor tabs can pop out and return", "[qml][editor][tabs][window]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var poppedEditorTabs: []")));
    REQUIRE(main.contains(QStringLiteral("function popOutActiveEditorTab()")));
    REQUIRE(main.contains(QStringLiteral("function popInEditorTab(tabId)")));
    REQUIRE(main.contains(QStringLiteral("function closePoppedEditorTab(tabId)")));
    REQUIRE(main.contains(QStringLiteral("function moveEditorTabToPoppedWindow(tabId, targetTabId)")));
    REQUIRE(main.contains(QStringLiteral("function moveMainEditorTabBefore(tabId, beforeTabId)")));
    REQUIRE(main.contains(QStringLiteral("function openPoppedPageInNewTab(pageId, windowId)")));
    REQUIRE(main.contains(QStringLiteral("function openCurrentPageInActiveWindow()")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"desktopEditorPopOutTabMenuItem\"")));
    REQUIRE(!main.contains(QStringLiteral("objectName: \"mobileEditorPopOutTabMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorWindowRepeater\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorWindowDropArea\"")));
    REQUIRE(main.contains(QStringLiteral("DropArea")));
    REQUIRE(main.contains(QStringLiteral("function finishMainEditorTabDrag(tabId, title, insideTabBar, insertIndex)")));
    REQUIRE(main.contains(QStringLiteral("root.popInEditorTab(poppedEditorWindow.activeTab.tabId)")));
    REQUIRE(main.contains(QStringLiteral("root.closePoppedEditorTab(modelData.tabId)")));
    REQUIRE(main.contains(QStringLiteral("readonly property int editorTabDragThresholdPx: 8")));
    REQUIRE(main.contains(QStringLiteral("drag.threshold: root.editorTabDragThresholdPx")));
    REQUIRE(main.contains(QStringLiteral("function editorTabDragThresholdReached(mouseArea, mouse)")));
    REQUIRE(main.contains(QStringLiteral("function editorTabInsertIndexAtX(tabRow, localX)")));
    REQUIRE(main.contains(QStringLiteral("function moveMainEditorTabToIndex(tabId, insertIndex)")));
    REQUIRE(main.contains(QStringLiteral("function previewMainEditorTabDrop(tabId, tabRow, localX)")));
    REQUIRE(main.contains(QStringLiteral("id: editorTabDragProxy")));
    REQUIRE(!main.contains(QStringLiteral("drag.target: editorTabDelegate")));
    REQUIRE(!main.contains(QStringLiteral("pressAndHoldInterval: 250")));
    REQUIRE(!main.contains(QStringLiteral("onPressAndHold:")));
}

TEST_CASE("QML: editor tab drag indexes are already relative to the remaining tabs", "[qml][editor][tabs][drag]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto functionStart = main.indexOf(QStringLiteral("function moveMainEditorTabToIndex(tabId, insertIndex)"));
    REQUIRE(functionStart >= 0);
    const auto functionBody = main.mid(functionStart, 900);
    REQUIRE(functionBody.contains(QStringLiteral("root.insertTabAt(mainResult.remaining, mainResult.tab, clampedIndex)")));
    REQUIRE_FALSE(functionBody.contains(QStringLiteral("insertIndex - 1")));
    REQUIRE_FALSE(functionBody.contains(QStringLiteral("adjustedIndex")));
}

TEST_CASE("QML: each editor tab owns independent page history", "[qml][editor][tabs][history]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property var editorTabHistoryById: ({})")));
    REQUIRE(main.contains(QStringLiteral("function editorTabHistory(tabId)")));
    REQUIRE(main.contains(QStringLiteral("function updateEditorTabHistory(tabId, back, forward)")));
    REQUIRE(main.contains(QStringLiteral("function activeEditorTabHistory()")));
    REQUIRE(main.contains(QStringLiteral("function updateActiveEditorTabHistory(back, forward)")));
    REQUIRE_FALSE(main.contains(QStringLiteral("property var viewBackHistory: []")));
    REQUIRE_FALSE(main.contains(QStringLiteral("property var viewForwardHistory: []")));
}

TEST_CASE("QML: mobile editor tab switching reloads active editor content", "[qml][editor][tabs][mobile]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function loadPageInMobileEditor(pageId)")));
    REQUIRE(main.contains(QStringLiteral("function loadCurrentPageInMobileEditor(pageId)")));
    REQUIRE(main.contains(QStringLiteral("property var mobileEditorPageItem: null")));
    REQUIRE(main.contains(QStringLiteral("root.mobileEditorPageItem = mobileEditorPage")));
    REQUIRE(main.contains(QStringLiteral("function onCurrentPageChanged()")));
    REQUIRE(main.contains(QStringLiteral("mobileEditorPage.loadPageInMobileEditor(root.currentPage.id)")));
    REQUIRE(main.contains(QStringLiteral("root.mobileEditorPageItem.loadPageInMobileEditor(pageId)")));
    REQUIRE(main.contains(QStringLiteral("mobileStack.currentItem.loadPageInMobileEditor(pageId)")));
    REQUIRE(main.contains(QStringLiteral("root.loadCurrentPageInMobileEditor(tab.pageId)")));
    REQUIRE(main.contains(QStringLiteral("root.loadCurrentPageInMobileEditor(id)")));
}

TEST_CASE("QML: mobile editor tabs allow closing and persist layout on app background", "[qml][editor][tabs][mobile]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("id: mobileTabRow")));
    REQUIRE(main.contains(QStringLiteral("z: 2")));
    REQUIRE(main.contains(QStringLiteral("onClicked: root.closeEditorTab(modelData.tabId)")));
    REQUIRE(main.contains(QStringLiteral("function persistShutdownUiState(reason)")));
    REQUIRE(main.contains(QStringLiteral("target: Qt.application")));
    REQUIRE(main.contains(QStringLiteral("function onStateChanged()")));
    REQUIRE(main.contains(QStringLiteral("Qt.ApplicationSuspended")));
    REQUIRE(main.contains(QStringLiteral("Qt.ApplicationHidden")));
    REQUIRE(main.contains(QStringLiteral("Qt.ApplicationInactive")));
    REQUIRE(main.contains(QStringLiteral("root.persistShutdownUiState(\"mobile-close-pop-editor\")")));
    REQUIRE(main.contains(QStringLiteral("root.persistShutdownUiState(\"closing\")")));
}

TEST_CASE("QML: editor tab drop targets stay available for secondary windows", "[qml][editor][tabs][window]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("objectName: \"editorTabBar\"")));
    REQUIRE(main.contains(QStringLiteral("Layout.preferredHeight: root.shouldShowEditorTabDropTarget ? editorTabFlow.implicitHeight + ThemeManager.spacingSmall : 0")));
    REQUIRE(main.contains(QStringLiteral("visible: root.shouldShowEditorTabDropTarget")));
    REQUIRE(main.contains(QStringLiteral("readonly property bool shouldShowEditorTabDropTarget: root.editorTabsVisible || root.poppedEditorTabs.length > 0")));
    REQUIRE(main.contains(QStringLiteral("function popInEditorTabAtIndex(tabId, insertIndex)")));
    REQUIRE(main.contains(QStringLiteral("root.popInEditorTabAtIndex(drop.text, root.editorTabInsertIndexAtX(editorTabFlow, drop.x - editorTabFlow.x))")));
}

TEST_CASE("QML: editor tab drags route cross-window drops from global release position", "[qml][editor][tabs][window]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function poppedEditorWindowIdAtGlobalPoint(globalX, globalY)")));
    REQUIRE(main.contains(QStringLiteral("function globalPointInMainEditorTabBar(globalX, globalY)")));
    REQUIRE(main.contains(QStringLiteral("function cursorIsInsideMainWindow()")));
    REQUIRE(main.contains(QStringLiteral("function moveEditorTabToPoppedWindowById(tabId, targetWindowId)")));
    REQUIRE(main.contains(QStringLiteral("EditorController")));
    REQUIRE(main.contains(QStringLiteral("function currentCursorGlobalPoint(fallbackItem, fallbackX, fallbackY)")));
    REQUIRE(main.contains(QStringLiteral("editorPointerController.cursorGlobalPosition()")));
    REQUIRE(main.contains(QStringLiteral("editorPointerController.cursorIsInsideItem(editorTabDropArea)")));
    REQUIRE(main.contains(QStringLiteral("editorPointerController.cursorPositionInItem(editorTabFlow)")));
    REQUIRE(main.contains(QStringLiteral("property var poppedEditorWindowObjects: ({})")));
    REQUIRE(main.contains(QStringLiteral("function rememberPoppedEditorWindowObject(windowId, windowObject)")));
    REQUIRE(main.contains(QStringLiteral("root.rememberPoppedEditorWindowObject(windowModel.windowId, poppedEditorWindow)")));
    REQUIRE(main.contains(QStringLiteral("editorPointerController.cursorIsOverWindow(windowObject)")));
    REQUIRE(main.contains(QStringLiteral("editorPointerController.cursorIsInsideWindow(windowObject)")));
    REQUIRE(main.contains(QStringLiteral("Qt.WindowTransparentForInput")));
    REQUIRE(main.contains(QStringLiteral("property var poppedEditorWindowGlobalBounds: ({})")));
    REQUIRE(main.contains(QStringLiteral("function rememberPoppedEditorWindowGlobalBounds(windowId, x, y, width, height)")));
    REQUIRE(main.contains(QStringLiteral("poppedEditorWindowDropArea.mapToGlobal(0, 0)")));
    REQUIRE(main.contains(QStringLiteral("root.debugUiLog(\"tab hit-test secondary window\"")));
    REQUIRE(main.contains(QStringLiteral("root.poppedEditorTabs = out")));
    REQUIRE(main.contains(QStringLiteral("const target = root.poppedEditorWindowById(targetWindowId)\n        if (!target) return false\n\n        const mainResult")));
    REQUIRE(main.contains(QStringLiteral("appRoot.moveEditorTabToPoppedWindowById(editorTabDragProxy.dragTabId, targetWindowId)")));
    REQUIRE(main.contains(QStringLiteral("appRoot.popInEditorTabAtIndex(modelData.tabId, insertIndex)")));
    REQUIRE(main.contains(QStringLiteral("insideMainWindow")));
    REQUIRE(main.contains(QStringLiteral("appRoot.debugUiLog(\"secondary tab returned to main fallback\"")));
    REQUIRE(main.contains(QStringLiteral("appRoot.debugUiLog(\"secondary tab release\"")));
    REQUIRE(!main.contains(QStringLiteral("Drag.dragType: Drag.Automatic")));
}

TEST_CASE("QML: popped editor windows expose editor controls", "[qml][editor][tabs][window]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorModeToggleButton\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorMenuButton\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorOptionsMenu\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorFullWidthMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorOpenTabMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorPopInMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"poppedEditorTabButton\"")));
    REQUIRE(main.contains(QStringLiteral("root.openPoppedPageInNewTab(poppedEditorWindow.activeTab.pageId, poppedEditorWindow.windowModel.windowId)")));
    REQUIRE(main.contains(QStringLiteral("appRoot.activatePoppedEditorTab(poppedEditorWindow.windowModel.windowId, modelData.tabId)")));
    REQUIRE(main.contains(QStringLiteral("MarkdownEditor")));
}

TEST_CASE("QML: editor exposes tab close and cycle shortcuts", "[qml][editor][tabs][shortcuts]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto shortcuts = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml"));
    const auto shortcutDialog = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    const auto settingsPage = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(!shortcuts.isEmpty());
    REQUIRE(!shortcutDialog.isEmpty());
    REQUIRE(!settingsPage.isEmpty());

    REQUIRE(shortcuts.contains(QStringLiteral("property string closeEditorTabShortcut: \"Ctrl+W\"")));
    REQUIRE(shortcuts.contains(QStringLiteral("property string previousEditorTabShortcut: \"Ctrl+PgUp\"")));
    REQUIRE(shortcuts.contains(QStringLiteral("property string nextEditorTabShortcut: \"Ctrl+PgDown\"")));
    REQUIRE(main.contains(QStringLiteral("sequence: ShortcutPreferences.closeEditorTabShortcut")));
    REQUIRE(main.contains(QStringLiteral("sequence: ShortcutPreferences.previousEditorTabShortcut")));
    REQUIRE(main.contains(QStringLiteral("sequence: ShortcutPreferences.nextEditorTabShortcut")));
    REQUIRE(main.contains(QStringLiteral("function closeActiveEditorTab()")));
    REQUIRE(main.contains(QStringLiteral("function cycleEditorTabs(direction)")));
    REQUIRE(shortcutDialog.contains(QStringLiteral("{ key: ShortcutPreferences.closeEditorTabShortcut, desc: \"Close tab\" }")));
    REQUIRE(settingsPage.contains(QStringLiteral("{ key: \"closeEditorTabShortcut\", label: \"Close tab\" }")));
}

TEST_CASE("QML: desktop editor tab close button stays above tab drag handler", "[qml][editor][tabs]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("objectName: \"editorTabCloseButton\"")));
    REQUIRE(main.contains(QStringLiteral("id: tabRow\n                                        z: 20")));
    REQUIRE(main.contains(QStringLiteral("id: tabMouse")));
    REQUIRE(main.contains(QStringLiteral("z: 10\n                                        anchors.fill: parent")));
}

TEST_CASE("QML: General preferences can persist editor tab layout", "[qml][editor][tabs][settings]") {
    const auto prefs = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    const auto page = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!prefs.isEmpty());
    REQUIRE(!page.isEmpty());
    REQUIRE(!main.isEmpty());

    REQUIRE(prefs.contains(QStringLiteral("property bool saveEditorTabLayoutOnClose: false")));
    REQUIRE(page.contains(QStringLiteral("id: saveEditorTabLayoutSwitch")));
    REQUIRE(page.contains(QStringLiteral("GeneralPreferences.saveEditorTabLayoutOnClose")));
    REQUIRE(main.contains(QStringLiteral("id: editorTabLayoutSettings")));
    REQUIRE(main.contains(QStringLiteral("function persistEditorTabLayout()")));
    REQUIRE(main.contains(QStringLiteral("function restoreEditorTabLayoutIfEnabled()")));
}
