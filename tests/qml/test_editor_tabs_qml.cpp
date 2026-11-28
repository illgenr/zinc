#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QFile>
#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QJSEngine>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QQuickItem>
#include <QPointer>
#include <QSignalSpy>
#include <QQmlIncubationController>
#include <QTest>
#include <memory>
#include "ui/qml_types.hpp"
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

TEST_CASE("QML: deferred block focus retains its cursor while waiting for a block", "[qml][editor][tabs][cursor-regression]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 640; visible: true
            BlockEditor { id: editor; anchors.fill: parent }
            function requestFocus() {
                editor.loadFromMarkdown("First paragraph")
                editor.focusBlockAtDeferred(1, 2)
            }
            function publishBlock() {
                editor.blocksModel.append({blockId: "delayed-block", blockType: "paragraph",
                    content: "Other paragraph", depth: 0, checked: false, collapsed: false,
                    language: "", headingLevel: 0})
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/DeferredCursor.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    REQUIRE(QMetaObject::invokeMethod(host.get(), "requestFocus"));
    QTest::qWait(120); // Let at least one 50-ms focus attempt precede publication.
    REQUIRE(QMetaObject::invokeMethod(host.get(), "publishBlock"));
    QTest::qWait(150);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->property("text").toString() == "Other paragraph");
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == 2);
}

TEST_CASE("QML: tabs restore independent cursor locations", "[qml][editor][tabs][cursor-regression]") {
    const auto markdown = GENERATE(false, true);
    const auto samePage = GENERATE(false, true);
    const auto width = GENERATE(480, 900);
    INFO("Markdown: " << markdown << ", same page: " << samePage << ", width: " << width);
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    const auto source = QString(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root
            width: %4; height: 640; visible: true
            property string tabId: "a"
            property bool samePage: %1
            function switchTab(id) {
                tabId = id
                editor.loadPage(samePage ? "cursor-a" : "cursor-" + id)
                Qt.callLater(() => editor.focusContent())
            }
            function focusSecondBlock() { %2 }
            function focusedBlock() {
                for (let i = 0; i < editor.blocksModel.count; ++i) {
                    const block = editor.blockItemAt(i)
                    if (block && block.textControl && block.textControl.activeFocus) return i
                }
                return -1
            }
            %3 {
                id: editor
                anchors.fill: parent
                cursorTabId: root.tabId
                pageTitle: "Title " + root.tabId
            }
            Component.onCompleted: {
                DataStore.resetDatabase()
                DataStore.applyPageUpdates([
                    {pageId: "cursor-a", title: "A", contentMarkdown: "First paragraph\n\nSecond paragraph", updatedAt: "2026-01-01 00:00:00"},
                    {pageId: "cursor-b", title: "B", contentMarkdown: "Other paragraph\n\nAnother paragraph", updatedAt: "2026-01-01 00:00:00"}
                ])
                switchTab("a")
            }
        }
    )").arg(samePage ? "true" : "false",
            markdown ? "editor.focusContentAt(20)" : "editor.focusBlockAt(1, 4)",
            markdown ? "MarkdownEditor" : "BlockEditor", QString::number(width));
    component.setData(source.toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/TabCursorHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(150);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "focusSecondBlock"));
    QTest::qWait(100);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == (markdown ? 20 : 4));
    QTest::keyClick(window, Qt::Key_Right);
    QTest::qWait(50);
    const auto hasCursorOverlay = [](auto&& self, QQuickItem* item) -> bool {
        if (item->objectName() == "localCursorIndicator") return true;
        for (auto* child : item->childItems()) {
            if (self(self, child)) return true;
        }
        return false;
    };
    CHECK_FALSE(hasCursorOverlay(hasCursorOverlay, window->contentItem()));
    window->contentItem()->forceActiveFocus();
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(150);
    REQUIRE(window->activeFocusItem());
    window->activeFocusItem()->setProperty("cursorPosition", 2);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "a")));
    QTest::qWait(150);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == (markdown ? 21 : 5));
    if (!markdown) {
        QVariant index;
        REQUIRE(QMetaObject::invokeMethod(host.get(), "focusedBlock", Q_RETURN_ARG(QVariant, index)));
        REQUIRE(index.toInt() == 1);
    }
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(150);
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == 2);

    const auto findTitle = [](auto&& self, QQuickItem* item) -> QQuickItem* {
        if (item->property("text").toString() == "Title b"
            && item->property("cursorPosition").isValid()) return item;
        for (auto* child : item->childItems()) {
            if (auto* title = self(self, child)) return title;
        }
        return nullptr;
    };
    auto* title = findTitle(findTitle, window->contentItem());
    REQUIRE(title);
    title->forceActiveFocus();
    title->setProperty("cursorPosition", 3);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "a")));
    QTest::qWait(150);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(150);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "Title b");
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == 3);
}

TEST_CASE("QML: visited tabs retain editors until closed", "[qml][editor][tabs][retained]") {
    const auto markdown = GENERATE(false, true);
    const auto samePage = GENERATE(false, true);
    const auto width = GENERATE(480, 900);
    const auto backward = GENERATE(false, true);
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    const auto source = QString(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root
            width: %3; height: 640; visible: true
            property var tabs: [{tabId: "a"}, {tabId: "b"}]
            property bool samePage: %2
            property alias cache: cache
            function switchTab(id) {
                cache.activeTabId = id
                const pageId = samePage ? "retained-a" : "retained-" + id
                cache.currentPage = {id: pageId, title: "Title " + id}
                cache.loadPage(pageId)
            }
            function closeFirstTab() { tabs = [{tabId: "b"}] }
            function changeFirstPage() {
                DataStore.savePageContentMarkdown("retained-a", "Updated paragraph")
            }
            EditorTabCache {
                id: cache
                anchors.fill: parent
                tabs: root.tabs
                editorComponent: Component {
                    %1 {
                        property var tabPage: null
                        anchors.fill: parent
                        pageTitle: tabPage ? tabPage.title : ""
                    }
                }
            }
            Component.onCompleted: {
                DataStore.resetDatabase()
                DataStore.applyPageUpdates([
                    {pageId: "retained-a", title: "A", contentMarkdown: "First paragraph", updatedAt: "2026-01-01 00:00:00"},
                    {pageId: "retained-b", title: "B", contentMarkdown: "Other paragraph", updatedAt: "2026-01-01 00:00:00"}
                ])
                switchTab("a")
            }
        }
    )").arg(markdown ? "MarkdownEditor" : "BlockEditor", samePage ? "true" : "false", QString::number(width));
    component.setData(source.toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/RetainedTabHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* cache = host->property("cache").value<QObject*>();
    REQUIRE(window);
    REQUIRE(cache);
    window->requestActivate();
    QTest::qWait(150);
    QPointer<QObject> firstEditor = cache->property("activeEditor").value<QObject*>();
    QPointer<QQuickItem> firstControl = window->activeFocusItem();
    REQUIRE(firstEditor);
    REQUIRE(firstControl);
    REQUIRE(firstControl->property("text").toString() == "First paragraph");
    firstControl->setProperty("cursorPosition", 4);
    QTest::keyClick(window, Qt::Key_X);
    firstControl->setProperty("cursorPosition", backward ? 8 : 2);
    for (int i = 0; i < 3; ++i)
        QTest::keyClick(window, backward ? Qt::Key_Left : Qt::Key_Right, Qt::ShiftModifier);
    const auto selectionStart = firstControl->property("selectionStart").toInt();
    const auto selectionEnd = firstControl->property("selectionEnd").toInt();
    const auto cursorPosition = firstControl->property("cursorPosition").toInt();
    REQUIRE(selectionStart != selectionEnd);
    const auto editedText = firstControl->property("text").toString();
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(150);
    REQUIRE(cache->property("activeEditor").value<QObject*>() != firstEditor);
    REQUIRE_FALSE(firstEditor->property("visible").toBool());
    REQUIRE(firstEditor->property("lastSavedMarkdown").toString().contains("Firsxt paragraph"));
    if (samePage) REQUIRE(window->activeFocusItem()->property("text").toString() == editedText);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "a")));
    QTest::qWait(150);
    REQUIRE(cache->property("activeEditor").value<QObject*>() == firstEditor);
    REQUIRE(window->activeFocusItem() == firstControl);
    REQUIRE(firstControl->property("text").toString() == editedText);
    REQUIRE(firstControl->property("cursorPosition").toInt() == cursorPosition);
    REQUIRE(firstControl->property("selectionStart").toInt() == selectionStart);
    REQUIRE(firstControl->property("selectionEnd").toInt() == selectionEnd);
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    QTest::qWait(100);
    REQUIRE(firstControl->property("text").toString() == "First paragraph");
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(150);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "changeFirstPage"));
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "a")));
    QTest::qWait(150);
    REQUIRE(cache->property("activeEditor").value<QObject*>() == firstEditor);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "Updated paragraph");
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    REQUIRE(QMetaObject::invokeMethod(host.get(), "closeFirstTab"));
    QTest::qWait(100);
    REQUIRE(firstEditor.isNull());
    REQUIRE(QMetaObject::invokeMethod(cache, "clear"));
    QTest::qWait(100);
    REQUIRE(cache->property("activeEditor").value<QObject*>() == nullptr);
}

TEST_CASE("QML: secondary tab activation preserves the window model", "[qml][editor][tabs][retained]") {
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    const auto start = main.indexOf("function activatePoppedEditorTab(");
    REQUIRE(start >= 0);
    int end = main.indexOf('{', start) + 1;
    int depth = 1;
    while (end < main.size() && depth > 0) {
        if (main[end] == '{') ++depth;
        if (main[end] == '}') --depth;
        ++end;
    }
    QJSEngine engine;
    auto result = engine.evaluate(R"(
        var original = [{windowId: 'window', activeTabId: 'a', tabs: [{tabId: 'a'}, {tabId: 'b'}]}];
        var root = {
            poppedEditorTabs: original, poppedEditorRevision: 0,
            poppedEditorWindowById: function(id) { return id === 'window' ? this.poppedEditorTabs[0] : null; },
            indexOfEditorTab: function(tabs, id) { return tabs.findIndex(function(t) { return t.tabId === id; }); },
            updatePoppedEditorWindow: function(id, tabs, active) {
                this.poppedEditorTabs = [{windowId: id, tabs: tabs, activeTabId: active}];
                this.poppedEditorRevision++;
            },
            debugUiLog: function() {}, tabLogTitle: function(tab) { return tab.tabId; }
        };
    )");
    REQUIRE_FALSE(result.isError());
    result = engine.evaluate("root.activatePoppedEditorTab = " + main.mid(start, end - start));
    REQUIRE_FALSE(result.isError());
    REQUIRE(engine.evaluate("root.activatePoppedEditorTab('window', 'b')").toBool());
    REQUIRE(engine.evaluate("root.poppedEditorTabs === original").toBool());
    REQUIRE(engine.evaluate("root.poppedEditorTabs[0].activeTabId").toString() == "b");
    REQUIRE(engine.evaluate("root.poppedEditorRevision").toInt() == 1);
    REQUIRE_FALSE(engine.evaluate("root.activatePoppedEditorTab('window', 'missing')").toBool());
}

TEST_CASE("QML: restored tabs warm after the first frame without taking focus", "[qml][editor][tabs][warmup]") {
    const auto markdown = GENERATE(false, true);
    const auto scenario = GENERATE(0, 1, 2);
    INFO("Markdown: " << markdown << ", scenario: " << scenario);
    zinc::ui::registerQmlTypes();
    QQmlIncubationController incubation;
    QQmlEngine engine;
    engine.setIncubationController(&incubation);
    QQmlComponent component(&engine);
    component.setData(QString(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root
            width: 480; height: 640; visible: false
            property alias cache: cache
            property var created: ({})
            property var cursorStates: ({})
            function cached(id) { return cache.entries[id] ? cache.entries[id].editor : null }
            function switchTab(id) {
                cache.activeTabId = id
                cache.currentPage = {id: "warm-" + id, title: "Title " + id}
                cache.loadPage("warm-" + id)
            }
            function removeThirdTab() { cache.tabs = cache.tabs.slice(0, 2) }
            function creationCount(id) { return created[id] || 0 }
            EditorTabCache {
                id: cache
                anchors.fill: parent
                startupWarmupEnabled: true
                tabs: [{tabId: "a", pageId: "warm-a"}, {tabId: "b", pageId: "warm-b"}, {tabId: "c", pageId: "warm-c"}]
                editorComponent: Component {
                    %1 {
                        property var tabPage: null
                        anchors.fill: parent
                        cursorStates: root.cursorStates
                        pageTitle: tabPage ? tabPage.title : ""
                        Component.onCompleted: root.created[cursorTabId] = (root.created[cursorTabId] || 0) + 1
                    }
                }
            }
            Component.onCompleted: {
                root.cursorStates[JSON.stringify(["b", "warm-b", "block"])] = {index: 0, pos: 3}
                root.cursorStates[JSON.stringify(["b", "warm-b", "markdown"])] = {title: false, pos: 3}
                DataStore.resetDatabase()
                DataStore.applyPageUpdates([
                    {pageId: "warm-a", title: "A", contentMarkdown: "First paragraph", updatedAt: "2026-01-01 00:00:00"},
                    {pageId: "warm-b", title: "B", contentMarkdown: "Second paragraph", updatedAt: "2026-01-01 00:00:00"},
                    {pageId: "warm-c", title: "C", contentMarkdown: "Third paragraph", updatedAt: "2026-01-01 00:00:00"}
                ])
                switchTab("a")
            }
        }
    )").arg(markdown ? "MarkdownEditor" : "BlockEditor").toUtf8(),
        QUrl("qrc:/qt/qml/zinc/tests/TabWarmupHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* cache = host->property("cache").value<QObject*>();
    REQUIRE(window);
    REQUIRE(cache);
    const auto cached = [&](const QString& id) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(host.get(), "cached", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, id)));
        return result.value<QObject*>();
    };
    QTest::qWait(100);
    REQUIRE(cached("a"));
    REQUIRE_FALSE(cached("b"));
    REQUIRE_FALSE(cached("c"));
    REQUIRE(incubation.incubatingObjectCount() == 0);
    auto* firstEditor = cached("a");
    QSignalSpy frames(window, &QQuickWindow::frameSwapped);
    window->show();
    window->requestActivate();
    for (int i = 0; i < 100 && incubation.incubatingObjectCount() == 0; ++i) QTest::qWait(10);
    REQUIRE_FALSE(frames.isEmpty());
    REQUIRE(incubation.incubatingObjectCount() > 0);
    REQUIRE(cache->property("activeEditor").value<QObject*>() == firstEditor);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->property("text").toString() == "First paragraph");
    if (scenario == 1) REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    if (scenario == 2) REQUIRE(QMetaObject::invokeMethod(cache, "clear"));
    if (scenario == 1) REQUIRE(QMetaObject::invokeMethod(host.get(), "removeThirdTab"));
    for (int i = 0; i < 100; ++i) {
        incubation.incubateFor(5);
        QTest::qWait(10);
    }
    if (scenario == 0) {
        REQUIRE(cached("c"));
        REQUIRE_FALSE(cached("c")->property("visible").toBool());
        REQUIRE_FALSE(cached("c")->property("enabled").toBool());
        REQUIRE(cached("c")->property("pageId").toString() == "warm-c");
    } else {
        REQUIRE_FALSE(cached("c"));
    }
    if (scenario == 2) {
        REQUIRE_FALSE(cached("a"));
        REQUIRE_FALSE(cached("b"));
        REQUIRE(cache->property("activeEditor").value<QObject*>() == nullptr);
        return;
    }
    auto* secondEditor = cached("b");
    REQUIRE(secondEditor);
    REQUIRE_FALSE(secondEditor->property("dirty").toBool());
    if (scenario == 0) {
        REQUIRE_FALSE(secondEditor->property("visible").toBool());
        REQUIRE_FALSE(secondEditor->property("enabled").toBool());
        REQUIRE(cache->property("activeEditor").value<QObject*>() == firstEditor);
        REQUIRE(window->activeFocusItem()->property("text").toString() == "First paragraph");
    }
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(100);
    REQUIRE(cache->property("activeEditor").value<QObject*>() == secondEditor);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "Second paragraph");
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == 3);
    QVariant count;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "creationCount", Q_RETURN_ARG(QVariant, count), Q_ARG(QVariant, "b")));
    REQUIRE(count.toInt() == 1);
}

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
    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"New tab\")")));
    REQUIRE(shortcutDialog.contains(QStringLiteral("{ key: ShortcutPreferences.openCurrentPageInNewTabShortcut, desc: qsTr(\"Open current page in new tab\") }")));
}

TEST_CASE("QML: PageTree context menu can open pages in a new tab", "[qml][pagetree][tabs]") {
    const auto pageTree = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!pageTree.isEmpty());
    REQUIRE(!main.isEmpty());

    REQUIRE(pageTree.contains(QStringLiteral("signal openPageInNewTabRequested(string pageId)")));
    REQUIRE(pageTree.contains(QStringLiteral("objectName: \"pageTreeOpenInNewTabMenuItem\"")));
    REQUIRE(pageTree.contains(QStringLiteral("text: qsTr(\"Open in new tab\")")));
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
    REQUIRE(main.contains(QStringLiteral("Layout.preferredHeight: root.shouldShowEditorTabDropTarget ? editorTabFlow.implicitHeight + desktopHeader.verticalPadding * 2 : 0")));
    REQUIRE(main.contains(QStringLiteral("visible: root.shouldShowEditorTabDropTarget")));
    REQUIRE(main.contains(QStringLiteral("readonly property bool shouldShowEditorTabDropTarget: root.editorTabsVisible || root.poppedEditorTabs.length > 0")));
    REQUIRE(main.contains(QStringLiteral("function popInEditorTabAtIndex(tabId, insertIndex)")));
    REQUIRE(main.contains(QStringLiteral("root.popInEditorTabAtIndex(drop.text, root.editorTabInsertIndexAtX(editorTabFlow, editorTabFlow.mapFromItem(editorTabDropArea, drop.x, drop.y).x))")));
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
    REQUIRE(main.contains(QStringLiteral("const target = root.poppedEditorWindowById(targetWindowId)\n        if (!target) return false")));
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
    REQUIRE(shortcutDialog.contains(QStringLiteral("{ key: ShortcutPreferences.closeEditorTabShortcut, desc: qsTr(\"Close tab\") }")));
    REQUIRE(settingsPage.contains(QStringLiteral("{ key: \"closeEditorTabShortcut\", label: qsTr(\"Close tab\") }")));
}

TEST_CASE("QML: desktop editor tab close button stays above tab drag handler", "[qml][editor][tabs]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("objectName: \"editorTabCloseButton\"")));
    REQUIRE(main.contains(QRegularExpression(QStringLiteral(R"(id: tabRow\s+z: 20)"))));
    REQUIRE(main.contains(QStringLiteral("id: tabMouse")));
    REQUIRE(main.contains(QRegularExpression(QStringLiteral(R"(z: 10\s+anchors.fill: parent)"))));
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
    REQUIRE(main.contains(QStringLiteral("DataStore.editorTabLayout()")));
    REQUIRE(main.contains(QStringLiteral("function persistEditorTabLayout()")));
    REQUIRE(main.contains(QStringLiteral("function restoreEditorTabLayoutIfEnabled()")));
}

TEST_CASE("QML: closed tabs reopen in reverse closing order", "[qml][editor][tabs][keyboard-regression]") {
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    QJSEngine engine;
    auto result = engine.evaluate(R"(
        var root = {
            editorTabs: [{tabId: 'a', pageId: 'one'}, {tabId: 'b', pageId: 'two'}, {tabId: 'c', pageId: 'three'}],
            closedEditorTabs: [], activeEditorTabId: 'c',
            saveSucceeds: true, workspaceChanging: false,
            flushWorkspaceEdits: function() { return this.saveSucceeds; },
            pageById: function(id) { return id !== 'deleted'; },
            activateEditorTab: function(id) { this.activeEditorTabId = id; return true; },
            insertTabAt: function(tabs, tab, index) { var out = tabs.slice(); out.splice(index, 0, tab); return out; }
        };
    )");
    REQUIRE_FALSE(result.isError());
    for (const auto& name : {QString("closeEditorTab"), QString("closeActiveEditorTab"), QString("reopenClosedEditorTab")}) {
        const auto start = main.indexOf("function " + name + "(");
        REQUIRE(start >= 0);
        const auto bodyStart = main.indexOf('{', start);
        int depth = 1;
        int end = bodyStart + 1;
        while (end < main.size() && depth > 0) {
            if (main[end] == '{') ++depth;
            if (main[end] == '}') --depth;
            ++end;
        }
        result = engine.evaluate("root." + name + " = " + main.mid(start, end - start));
        INFO(result.toString().toStdString());
        REQUIRE_FALSE(result.isError());
    }
    REQUIRE(engine.evaluate("root.reopenClosedEditorTab()").toBool() == false);
    engine.evaluate("root.saveSucceeds = false");
    REQUIRE_FALSE(engine.evaluate("root.closeActiveEditorTab()").toBool());
    REQUIRE(engine.evaluate("root.editorTabs.length").toInt() == 3);
    REQUIRE(engine.evaluate("root.closedEditorTabs.length").toInt() == 0);
    REQUIRE(engine.evaluate("root.activeEditorTabId").toString() == "c");
    engine.evaluate("root.saveSucceeds = true");

    REQUIRE(engine.evaluate("root.closeActiveEditorTab()").toBool());
    REQUIRE(engine.evaluate("root.closeActiveEditorTab()").toBool());
    REQUIRE(engine.evaluate("root.editorTabs.length").toInt() == 1);
    engine.evaluate("root.closeEditorTab('a')");
    REQUIRE(engine.evaluate("root.closedEditorTabs.length").toInt() == 2);
    REQUIRE(engine.evaluate("root.reopenClosedEditorTab()").toBool());
    REQUIRE(engine.evaluate("root.activeEditorTabId").toString() == "b");
    REQUIRE(engine.evaluate("root.reopenClosedEditorTab()").toBool());
    REQUIRE(engine.evaluate("root.editorTabs.map(function(t) { return t.tabId; }).join(',')").toString() == "a,b,c");
    REQUIRE(engine.evaluate("root.activeEditorTabId").toString() == "c");
    REQUIRE_FALSE(engine.evaluate("root.reopenClosedEditorTab()").toBool());
    engine.evaluate("root.closeEditorTab('c'); root.closedEditorTabs[0].tab.pageId = 'deleted'");
    REQUIRE_FALSE(engine.evaluate("root.reopenClosedEditorTab()").toBool());
}

TEST_CASE("QML: reopen closed tab shortcut appears in shortcut help and settings", "[qml][editor][tabs][keyboard-regression]") {
    const auto prefs = readAllText(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml");
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    const auto help = readAllText(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml");
    const auto settings = readAllText(":/qt/qml/zinc/qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml");
    REQUIRE(prefs.contains("property string reopenClosedEditorTabShortcut: \"Ctrl+Shift+T\""));
    REQUIRE(main.contains("sequence: ShortcutPreferences.reopenClosedEditorTabShortcut"));
    REQUIRE(help.contains("key: ShortcutPreferences.reopenClosedEditorTabShortcut, desc: qsTr(\"Reopen last closed tab\")"));
    REQUIRE(settings.contains("key: \"reopenClosedEditorTabShortcut\", label: qsTr(\"Reopen last closed tab\")"));
}

TEST_CASE("QML: keyboard tab cycling focuses the active editor", "[qml][editor][tabs][keyboard-regression]") {
    const auto mode = GENERATE(0, 1, 2);
    const bool mobile = mode == 2;
    INFO("Editor variant: " << mode);
    zinc::ui::registerQmlTypes();
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    QString functions;
    for (const auto& name : {QString("cycleEditorTabs"), QString("activeEditorTabIndex"), QString("focusActiveEditor")}) {
        const auto start = main.indexOf("function " + name + "(");
        REQUIRE(start >= 0);
        int end = main.indexOf('{', start) + 1;
        int depth = 1;
        while (end < main.size() && depth > 0) {
            if (main[end] == '{') ++depth;
            if (main[end] == '}') --depth;
            ++end;
        }
        functions += main.mid(start, end - start) + '\n';
    }
    QQmlEngine engine;
    QQmlComponent component(&engine);
    const auto source = QString(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root
            width: 900; height: 700; visible: true
            property var editorTabs: [{tabId: "a"}, {tabId: "b"}]
            property string activeEditorTabId: "a"
            property int editorMode: 0
            property bool isMobile: false
            property var mobileEditorPageItem: Item {
                function focusEditorContent() { blockEditor.focusContent() }
            }
            function scheduleLater(callback) { Qt.callLater(callback) }
            function activateEditorTab(tabId) {
                activeEditorTabId = tabId
                blockEditor.blocksModel.clear()
                blockEditor.blocksModel.append({blockId: tabId, blockType: "paragraph", content: "Tab " + tabId})
                return true
            }
            function focusEditor() { root.focusActiveEditor() }
            function editorHasFocus() {
                if (editorMode === 1) {
                    let focus = root.activeFocusItem
                    while (focus) {
                        if (focus === markdownEditor) return true
                        focus = focus.parent
                    }
                    return false
                }
                const block = blockEditor.blockItemAt(0)
                return block && block.textControl && block.textControl.activeFocus
            }
            BlockEditor { id: blockEditor; anchors.fill: parent; visible: root.editorMode === 0 }
            MarkdownEditor { id: markdownEditor; anchors.fill: parent; visible: root.editorMode === 1 }
            Shortcut { sequence: ShortcutPreferences.previousEditorTabShortcut; onActivated: root.cycleEditorTabs(-1) }
            Shortcut { sequence: ShortcutPreferences.nextEditorTabShortcut; onActivated: root.cycleEditorTabs(1) }
            Component.onCompleted: activateEditorTab("a")
    )") + functions + "}";
    component.setData(source.toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/EditorTabFocusHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    host->setProperty("editorMode", mode == 1 ? 1 : 0);
    host->setProperty("isMobile", mobile);
    window->requestActivate();
    QTest::qWait(100);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "focusEditor"));
    QTest::qWait(100);
    QVariant focused;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "editorHasFocus", Q_RETURN_ARG(QVariant, focused)));
    REQUIRE(focused.toBool());
    for (const auto key : {Qt::Key_PageDown, Qt::Key_PageUp}) {
        QTest::keyClick(window, key, Qt::ControlModifier);
        QTest::qWait(100);
        REQUIRE(host->property("activeEditorTabId").toString() == (key == Qt::Key_PageDown ? "b" : "a"));
        REQUIRE(QMetaObject::invokeMethod(host.get(), "editorHasFocus", Q_RETURN_ARG(QVariant, focused)));
        REQUIRE(focused.toBool());
        auto* text = window->activeFocusItem();
        REQUIRE(text);
        const auto before = text->property("text").toString();
        QTest::keyClick(window, Qt::Key_X);
        REQUIRE(text->property("text").toString().size() == before.size() + 1);
    }
}

TEST_CASE("QML: tabs retain multi-block selections", "[qml][editor][tabs][selection]") {
    const auto backward = GENERATE(false, true);
    const auto width = GENERATE(480, 900);
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(QString(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: %1; height: 640; visible: true
            property alias cache: cache
            function switchTab(id) {
                cache.activeTabId = id
                cache.currentPage = {id: "selection-" + id, title: id}
                cache.loadPage("selection-" + id)
            }
            function selectionSnapshot() {
                const selections = []
                for (let i = 0; i < cache.activeEditor.blocksModel.count; ++i) {
                    const tc = cache.activeEditor.blockItemAt(i).textControl
                    selections.push([tc.selectionStart, tc.selectionEnd])
                }
                return JSON.stringify(selections)
            }
            EditorTabCache {
                id: cache
                anchors.fill: parent
                tabs: [{tabId: "a"}, {tabId: "b"}]
                editorComponent: Component {
                    BlockEditor { property var tabPage; anchors.fill: parent }
                }
            }
            Component.onCompleted: {
                DataStore.resetDatabase()
                DataStore.applyPageUpdates([
                    {pageId: "selection-a", title: "A", contentMarkdown: "First paragraph\n\nSecond paragraph", updatedAt: "2026-01-01 00:00:00"},
                    {pageId: "selection-b", title: "B", contentMarkdown: "Other paragraph", updatedAt: "2026-01-01 00:00:00"}
                ])
                switchTab("a")
            }
        }
    )").arg(width).toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/TabSelectionHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(150);
    auto* cache = host->property("cache").value<QObject*>();
    REQUIRE(cache);
    auto* editor = cache->property("activeEditor").value<QObject*>();
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, backward ? 1 : 0), Q_ARG(QVariant, 3)));
    for (int i = 0; i < 2; ++i) {
        QTest::keyClick(window, backward ? Qt::Key_Up : Qt::Key_Down, Qt::ShiftModifier);
        QTest::qWait(150);
    }
    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(QMetaObject::invokeMethod(editor, "applyCrossBlockSelection"));
    QVariant selectedRanges;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "selectionSnapshot", Q_RETURN_ARG(QVariant, selectedRanges)));
    const QStringList properties{"selectionAnchorBlockIndex", "selectionFocusBlockIndex", "selectionAnchorPos", "selectionFocusPos"};
    QVariantList before;
    for (const auto& name : properties) before.append(editor->property(name.toUtf8()));
    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    const auto copied = QGuiApplication::clipboard()->text();
    REQUIRE(copied.contains("\n"));
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "b")));
    QTest::qWait(150);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "switchTab", Q_ARG(QVariant, "a")));
    QTest::qWait(150);
    for (int i = 0; i < properties.size(); ++i)
        REQUIRE(editor->property(properties[i].toUtf8()) == before[i]);
    QVariant restoredRanges;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "selectionSnapshot", Q_RETURN_ARG(QVariant, restoredRanges)));
    REQUIRE(restoredRanges == selectedRanges);
    REQUIRE(window->activeFocusItem()->property("selectionColor").value<QColor>().alpha() == 0);
    REQUIRE(window->activeFocusItem()->property("selectedTextColor").value<QColor>() ==
            window->activeFocusItem()->property("color").value<QColor>());
    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    REQUIRE(QGuiApplication::clipboard()->text() == copied);
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    REQUIRE(window->activeFocusItem()->property("selectionColor").value<QColor>().alpha() > 0);
}


TEST_CASE("QML: releasing an editor cache flushes hidden tabs and preserves failed edits", "[workspace][qml][editor][cache-release]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import zinc
        EditorTabCache {
            id: cache
            property var first
            property var second
            editorComponent: Component {
                Item {
                    property string pageId: "pending"
                    property bool dirty: true
                    property bool failSave: false
                    property int flushCalls: 0
                    property bool cleared: false
                    function flushIfDirty() {
                        ++flushCalls
                        if (failSave) return false
                        dirty = false
                        return true
                    }
                    function clearPage() { cleared = true; pageId = "" }
                    function releaseReplSessions() {}
                }
            }
            function allowRetry() { second.failSave = false }
            function entryCount() { return Object.keys(entries).length }
            Component.onCompleted: {
                first = editorComponent.createObject(cache, {visible: true})
                second = editorComponent.createObject(cache, {visible: false, failSave: true})
                entries = {a: {editor: first}, b: {editor: second}}
                activeEditor = first
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/CacheRelease.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> cache(component.create());
    REQUIRE(cache);
    auto* first = cache->property("first").value<QObject*>();
    auto* second = cache->property("second").value<QObject*>();
    REQUIRE(first);
    REQUIRE(second);
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "release", Q_RETURN_ARG(QVariant, result)));
    REQUIRE_FALSE(result.toBool());
    REQUIRE(second->property("dirty").toBool());
    REQUIRE_FALSE(first->property("cleared").toBool());
    REQUIRE_FALSE(second->property("cleared").toBool());
    REQUIRE(cache->property("activeEditor").value<QObject*>() == first);
    REQUIRE(first->property("flushCalls").toInt() == 1);
    REQUIRE(second->property("flushCalls").toInt() == 1);
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "allowRetry"));
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "release", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE_FALSE(second->property("dirty").toBool());
    REQUIRE(first->property("cleared").toBool());
    REQUIRE(second->property("cleared").toBool());
    REQUIRE(first->property("pageId").toString().isEmpty());
    REQUIRE(second->property("pageId").toString().isEmpty());
    REQUIRE_FALSE(cache->property("activeEditor").value<QObject*>());
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "entryCount", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toInt() == 0);
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "release", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
}


TEST_CASE("QML: removing cached tabs retains failed saves for retry", "[workspace][qml][editor][cache-removal]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import zinc
        EditorTabCache {
            id: cache
            property var draft
            function removeTab() { tabs = [] }
            function restoreTab() { tabs = [{tabId: "draft"}] }
            function entryCount() { return Object.keys(entries).length }
            editorComponent: Component {
                Item {
                    property string pageId: "draft-page"
                    property string content: "Unsaved text"
                    property string savedContent: ""
                    property bool dirty: true
                    property bool failSave: true
                    function flushIfDirty() {
                        if (failSave) return false
                        savedContent = content
                        dirty = false
                        return true
                    }
                }
            }
            Component.onCompleted: {
                tabs = [{tabId: "draft"}]
                draft = editorComponent.createObject(cache)
                entries = {draft: {editor: draft}}
                activeEditor = draft
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/CacheRemoval.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> cache(component.create());
    REQUIRE(cache);
    QPointer<QObject> draft = cache->property("draft").value<QObject*>();
    REQUIRE(draft);
    const bool active = GENERATE(false, true);
    if (!active) REQUIRE(cache->setProperty("activeEditor", QVariant::fromValue<QObject*>(nullptr)));
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "removeTab"));
    QTest::qWait(1);
    REQUIRE(draft);
    REQUIRE(draft->property("dirty").toBool());
    REQUIRE(draft->property("content").toString() == "Unsaved text");
    REQUIRE(cache->property("activeEditor").value<QObject*>() == (active ? draft.data() : nullptr));
    QVariant count;
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "entryCount", Q_RETURN_ARG(QVariant, count)));
    REQUIRE(count.toInt() == 1);
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "restoreTab"));
    REQUIRE(cache->property("draft").value<QObject*>() == draft);
    REQUIRE(draft->setProperty("failSave", false));
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "removeTab"));
    REQUIRE(draft->property("savedContent").toString() == "Unsaved text");
    REQUIRE_FALSE(draft->property("dirty").toBool());
    REQUIRE(cache->property("activeEditor").value<QObject*>() == nullptr);
    REQUIRE(QMetaObject::invokeMethod(cache.get(), "entryCount", Q_RETURN_ARG(QVariant, count)));
    REQUIRE(count.toInt() == 0);
    QTest::qWait(1);
    REQUIRE_FALSE(draft);
}

TEST_CASE("QML: workspace cache release waits for every window and editor mode", "[workspace][qml][editor][cache-release]") {
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    QJSEngine engine;
    REQUIRE_FALSE(engine.evaluate(R"JS(
        var calls = [];
        function cache(name, succeeds) {
            return {flushAll: function() { calls.push('flush:' + name); return succeeds; },
                    clear: function() { calls.push('clear:' + name); }};
        }
        var mobileEditorCache = cache('mobile', true);
        var desktopBlockEditorCache = cache('block', true);
        var desktopMarkdownEditorCache = cache('markdown', true);
        var detached = cache('detached', false);
        var root = {pendingTitleEdits: {}, mobileEditorPageItem: {editorCaches: [mobileEditorCache]},
                    poppedEditorWindowObjects: {window: {editorCaches: [detached]}}};
    )JS").isError());
    for (const auto name : {"workspaceEditorCaches", "flushAllEditors", "releaseEditorCaches"}) {
        const auto start = main.indexOf(QString("function %1(").arg(name));
        REQUIRE(start >= 0);
        int end = main.indexOf('{', start) + 1;
        int depth = 1;
        while (end < main.size() && depth > 0) {
            if (main[end] == '{') ++depth;
            if (main[end] == '}') --depth;
            ++end;
        }
        const auto result = engine.evaluate(QString("root.%1 = ").arg(name) + main.mid(start, end - start));
        INFO(result.toString().toStdString());
        REQUIRE_FALSE(result.isError());
    }
    REQUIRE_FALSE(engine.evaluate("root.releaseEditorCaches()").toBool());
    REQUIRE(engine.evaluate("calls.join(',')").toString() == "flush:mobile,flush:block,flush:markdown,flush:detached");
    REQUIRE_FALSE(engine.evaluate("calls = []; detached.flushAll = function() { calls.push('flush:detached'); return true; }").isError());
    REQUIRE(engine.evaluate("root.releaseEditorCaches()").toBool());
    REQUIRE(engine.evaluate("calls.join(',')").toString() == "flush:mobile,flush:block,flush:markdown,flush:detached,clear:mobile,clear:block,clear:markdown,clear:detached");
}
