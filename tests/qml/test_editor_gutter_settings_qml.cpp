#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTest>
#include <cmath>
#include <memory>
#include "ui/qml_types.hpp"

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: SettingsDialog exposes editor gutter setting", "[qml][settings][editor]") {
    const auto dialogContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    const auto editorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/EditorSettingsPage.qml"));
    REQUIRE(!dialogContents.isEmpty());
    REQUIRE(!editorContents.isEmpty());

    REQUIRE(dialogContents.contains(QStringLiteral("Editor")));
    REQUIRE(editorContents.contains(QStringLiteral("Gutter position")));
    REQUIRE(editorContents.contains(QStringLiteral("gutterPositionPx")));
}

TEST_CASE("QML: SettingsDialog exposes todo behavior settings", "[qml][settings][editor]") {
    const auto editorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/EditorSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/editor/EditorPreferences.qml"));
    REQUIRE(!editorContents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());

    REQUIRE(editorContents.contains(QStringLiteral("To Do behavior")));
    REQUIRE(editorContents.contains(QStringLiteral("Grey out checked items")));
    REQUIRE(editorContents.contains(QStringLiteral("Strikethrough checked items")));
    REQUIRE(editorContents.contains(QStringLiteral("todoGreyCheckedItems")));
    REQUIRE(editorContents.contains(QStringLiteral("todoStrikethroughCheckedItems")));

    REQUIRE(preferencesContents.contains(QStringLiteral("property bool todoGreyCheckedItems: true")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool todoStrikethroughCheckedItems: true")));
}

TEST_CASE("QML: SettingsDialog exposes editor statistics settings", "[qml][settings][editor]") {
    const auto editorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/EditorSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/editor/EditorPreferences.qml"));
    const auto blockEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    const auto markdownEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    REQUIRE(!editorContents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());
    REQUIRE(!blockEditorContents.isEmpty());
    REQUIRE(!markdownEditorContents.isEmpty());

    REQUIRE(editorContents.contains(QStringLiteral("Statistics")));
    REQUIRE(editorContents.contains(QStringLiteral("Status bar location")));
    REQUIRE(editorContents.contains(QStringLiteral("Under page title")));
    REQUIRE(editorContents.contains(QStringLiteral("Bottom")));
    REQUIRE(editorContents.contains(QStringLiteral("Display block count")));
    REQUIRE(editorContents.contains(QStringLiteral("checked: EditorPreferences.showBlockCount")));
    REQUIRE(editorContents.contains(QStringLiteral("Display word count")));
    REQUIRE(editorContents.contains(QStringLiteral("Display character count")));
    REQUIRE(editorContents.contains(QStringLiteral("Display created date/time")));
    REQUIRE(editorContents.contains(QStringLiteral("Display last updated date/time")));

    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showBlockCount: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showWordCount: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showCharacterCount: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showCreatedDateTime: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showUpdatedDateTime: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property string editorStatsBarLocation: \"title\"")));

    REQUIRE(blockEditorContents.contains(QStringLiteral("function shouldUpdateEditorStats()")));
    REQUIRE(blockEditorContents.contains(QStringLiteral("if (!shouldUpdateEditorStats()) return")));
    REQUIRE(blockEditorContents.contains(QStringLiteral("editorStatsBarLocation === \"bottom\"")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("function shouldUpdateEditorStats()")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("if (!shouldUpdateEditorStats()) return")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("editorStatsBarLocation === \"bottom\"")));
}

TEST_CASE("QML: SettingsDialog exposes jump-to-new-page setting", "[qml][settings][pagetree]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/PageTreeSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    REQUIRE(!contents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("Jump to new page on creation")));
    REQUIRE(contents.contains(QStringLiteral("jumpToNewPageOnCreate")));
    REQUIRE(contents.contains(QStringLiteral("Page tree left click")));
    REQUIRE(contents.contains(QStringLiteral("Focus editor")));
    REQUIRE(contents.contains(QStringLiteral("Focus page tree")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property string pageTreeLeftClickFocusBehavior: \"editor\"")));
}

TEST_CASE("QML: General settings expose editor breadcrumb alignment", "[qml][settings][general]") {
    const auto generalContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    const auto blockEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    const auto markdownEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    const auto breadcrumbContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BreadcrumbTrail.qml"));
    REQUIRE(!generalContents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());
    REQUIRE(!blockEditorContents.isEmpty());
    REQUIRE(!markdownEditorContents.isEmpty());
    REQUIRE(!breadcrumbContents.isEmpty());

    REQUIRE(generalContents.contains(QStringLiteral("Breadcrumb alignment")));
    REQUIRE(generalContents.contains(QStringLiteral("breadcrumbAlignment")));
    REQUIRE(generalContents.contains(QStringLiteral("qsTr(\"Left\"), qsTr(\"Right\")")));

    REQUIRE(preferencesContents.contains(QStringLiteral("property string breadcrumbAlignment: \"left\"")));
    REQUIRE(preferencesContents.contains(QStringLiteral("item.breadcrumbAlignment === \"right\" ? \"right\" : \"left\"")));

    REQUIRE(blockEditorContents.contains(QStringLiteral("objectName: \"blockEditorBreadcrumbTrail\"")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("objectName: \"markdownEditorBreadcrumbTrail\"")));
    REQUIRE(blockEditorContents.contains(QStringLiteral("alignment: pageHeaderLayout.compact ? \"right\" : GeneralPreferences.breadcrumbAlignment")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("alignment: GeneralPreferences.breadcrumbAlignment")));

    REQUIRE(breadcrumbContents.contains(QStringLiteral("signal pageSelected(string pageId)")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("function buildBreadcrumbPages()")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("layoutDirection: root.normalizedAlignment() === \"right\" ? Qt.RightToLeft : Qt.LeftToRight")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("root.pageSelected(modelData.pageId || \"\")")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("color: crumbMouse.enabled ? ThemeManager.accent : ThemeManager.textMuted")));
}

TEST_CASE("QML: breadcrumbs begin with the owning notebook", "[qml][bugfix]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        BreadcrumbTrail {
            pageId: "child"
            availablePages: [
                { pageId: "parent", title: "Parent", notebookId: "book" },
                { pageId: "child", title: "Child", parentId: "parent", notebookId: "book" }
            ]
            availableNotebooks: [{ id: "book", name: "My notebook" }]
            function labels() { return breadcrumbPages.map(p => p.title).join(" / ") }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/BreadcrumbHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> trail(component.create());
    REQUIRE(trail);
    QVariant labels;
    REQUIRE(QMetaObject::invokeMethod(trail.get(), "labels", Q_RETURN_ARG(QVariant, labels)));
    REQUIRE(labels.toString() == "My notebook / Parent");
}

TEST_CASE("QML: explicit page navigation focuses its requested destination", "[qml][bugfix]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto start = main.indexOf("function navigateToPage(pageId, options)");
    const auto end = main.indexOf("function replacementPageIdAfterShareRevocation", start);
    REQUIRE(start >= 0);
    QQmlEngine engine;
    auto setup = engine.evaluate(R"(
        var focused = "";
        var root = {
            pageById: id => ({id: id}),
            pushCurrentPageToBackHistoryFor: () => {},
            activeEditorTabHistory: () => ({back: []}),
            updateActiveEditorTabHistory: () => {},
            setActiveEditorTabPage: () => {},
            currentPageFromPage: p => p,
            loadCurrentPageInActiveEditor: () => {},
            loadCurrentPageInMobileEditor: () => {},
            focusActiveEditor: target => { focused = target; }
        };
        var DataStore = null, pageTree = {}, isMobile = false;
        var mobileStack = {depth: 2};
        function scheduleLater(f) { f(); }
    )");
    REQUIRE_FALSE(setup.isError());
    REQUIRE_FALSE(engine.evaluate(main.mid(start, end - start)).isError());
    for (const auto& mobile : {QStringLiteral("false"), QStringLiteral("true")}) {
        REQUIRE_FALSE(engine.evaluate("isMobile = " + mobile).isError());
        for (const auto& target : {QStringLiteral("title"), QStringLiteral("content")}) {
            auto result = engine.evaluate("focused = ''; navigateToPage('new', {focusTarget: '" + target + "'}); focused");
            INFO(result.toString().toStdString());
            REQUIRE(result.toString() == target);
        }
    }
}

TEST_CASE("QML: explicit content focus leaves a saved title cursor", "[qml][bugfix]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    QString editorType;
    SECTION("Hybrid") { editorType = "BlockEditor"; }
    SECTION("Markdown") { editorType = "MarkdownEditor"; }
    INFO(editorType.toStdString());
    component.setData(("import QtQuick\nimport QtQuick.Controls\nimport zinc\n"
        "ApplicationWindow { width: 800; height: 600; visible: true; " + editorType +
        " { id: editor; objectName: 'editor'; anchors.fill: parent; pageTitle: 'New page'; Component.onCompleted: loadPage('focus-test') } "
        "function focusTitle() { editor.focusTitleAtEnd() } "
        "function focusBody() { editor.focusContent(true) } "
        "function queueBodyThenTitle() { editor.focusContent(true); editor.focusTitleAtEnd() } "
        "}").toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/CreationFocusHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    QTest::qWait(100);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "focusTitle"));
    QTest::qWait(50);
    auto* title = window->activeFocusItem();
    REQUIRE(title);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "focusBody"));
    QTest::qWait(100);
    REQUIRE(window->activeFocusItem() != title);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "queueBodyThenTitle"));
    QTest::qWait(100);
    REQUIRE(window->activeFocusItem() == title);
}

TEST_CASE("QML: breadcrumbs wrap ancestors before omitting the earliest ones", "[qml][breadcrumbs][header-fixes]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Window { width: 800; height: 600; visible: true
        BreadcrumbTrail {
            objectName: "trail"
            width: 140; alignment: "right"; pageId: "child"
            availablePages: [
                { pageId: "parent", title: "Parent page", notebookId: "book" },
                { pageId: "child", title: "Current page", parentId: "parent", notebookId: "book" }
            ]
            availableNotebooks: [{ id: "book", name: "My notebook" }]
            function deepPath() {
                const tokens = buildDisplayTokens([0, 1, 2, 3, 4].map(i => ({title: "Ancestor " + i, pageId: "p" + i})))
                const rows = buildDisplayRows(tokens, 100)
                return rows.map(row => row.filter(token => token.kind === "page").map(token => token.text).join("/")).join("|")
            }

        }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/BreadcrumbWrap.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* trail = host->findChild<QQuickItem*>("trail");
    REQUIRE(trail);
    QTest::qWait(30);
    const auto label = [&](const QString& text) {
        const auto find = [&](auto&& self, QQuickItem* parent) -> QQuickItem* {
            for (auto* item : parent->childItems()) {
                if (item->property("text").toString() == text) return item;
                if (auto* found = self(self, item)) return found;
            }
            return nullptr;
        };
        return find(find, trail);
    };
    QVariant deepPath;
    REQUIRE(QMetaObject::invokeMethod(trail, "deepPath", Q_RETURN_ARG(QVariant, deepPath)));
    CHECK(deepPath.toString() == "Ancestor 2|Ancestor 3|Ancestor 4");
    trail->setProperty("titleHeight", 200);
    REQUIRE(QMetaObject::invokeMethod(trail, "deepPath", Q_RETURN_ARG(QVariant, deepPath)));
    CHECK(deepPath.toString() == "Ancestor 0|Ancestor 1|Ancestor 2|Ancestor 3|Ancestor 4");
    trail->setProperty("titleHeight", 0);
    auto* notebook = label("My notebook");
    auto* parent = label("Parent page");
    REQUIRE(notebook);
    REQUIRE(parent);
    CHECK_FALSE(label("Current page"));
    CHECK(notebook->mapToItem(trail, QPointF()).y() < parent->mapToItem(trail, QPointF()).y());
    CHECK(trail->height() > parent->height());
    trail->setWidth(20);
    QTest::qWait(30);
    parent = label("Parent page");
    REQUIRE(parent);
    CHECK(parent->property("truncated").toBool());
    CHECK(parent->width() <= trail->width());
    trail->setWidth(600);
    QTest::qWait(30);
    notebook = label("My notebook");
    parent = label("Parent page");
    REQUIRE(notebook);
    REQUIRE(parent);
    CHECK(notebook->mapToItem(trail, QPointF()).y() == parent->mapToItem(trail, QPointF()).y());
    CHECK(notebook->mapToItem(trail, QPointF()).x() < parent->mapToItem(trail, QPointF()).x());

}

TEST_CASE("QML: block count follows editor content and statistics location", "[qml][settings][block-count][header-fixes]") {
    zinc::ui::registerQmlTypes();
    for (const auto& type : {QStringLiteral("BlockEditor"), QStringLiteral("MarkdownEditor")}) {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        const auto populate = type == "BlockEditor"
            ? QStringLiteral("editor.loadFromMarkdown(text)")
            : QStringLiteral("editorText.text = text; editor.parseMarkdownForCursorSync()");
        component.setData((QStringLiteral(R"(
            import QtQuick
            import QtQuick.Controls
            import zinc
            ApplicationWindow {
                width: 800; height: 600; visible: true
                property var editorText: null
                function showCount(value) { EditorPreferences.showBlockCount = value }
                function location(value) { EditorPreferences.editorStatsBarLocation = value }
                function populate(text) { )") + populate + " } " + type +
            " { id: editor; objectName: 'editor'; anchors.fill: parent } }").toUtf8(),
            QUrl("qrc:/qt/qml/zinc/tests/BlockCount.qml"));
        INFO(type.toStdString() << component.errorString().toStdString());
        std::unique_ptr<QObject> host(component.create());
        REQUIRE(host);
        auto* editor = host->findChild<QObject*>("editor");
        REQUIRE(editor);
        if (type == "MarkdownEditor") {
            auto* text = host->findChild<QObject*>("markdownEditorTextArea");
            REQUIRE(text);
            host->setProperty("editorText", QVariant::fromValue(text));
        }
        REQUIRE(QMetaObject::invokeMethod(host.get(), "populate", Q_ARG(QVariant, "One\n\nTwo")));
        REQUIRE(QMetaObject::invokeMethod(host.get(), "showCount", Q_ARG(QVariant, true)));
        QTest::qWait(30);
        CHECK(editor->property("bodyBlockCount").toInt() == 2);
        CHECK(host->findChild<QQuickItem*>("titleBlockCount")->property("text").toString() == "2 blocks");
        auto* titleCount = host->findChild<QQuickItem*>("titleBlockCount");
        auto* bottomCount = host->findChild<QQuickItem*>("bottomBlockCount");
        REQUIRE(titleCount);
        REQUIRE(bottomCount);
        CHECK(titleCount->isVisible());
        CHECK_FALSE(bottomCount->isVisible());
        REQUIRE(QMetaObject::invokeMethod(host.get(), "location", Q_ARG(QVariant, "bottom")));
        QTest::qWait(30);
        CHECK_FALSE(titleCount->isVisible());
        CHECK(bottomCount->isVisible());
        REQUIRE(QMetaObject::invokeMethod(host.get(), "populate", Q_ARG(QVariant, "One")));
        QTest::qWait(30);
        CHECK(bottomCount->property("text").toString() == "1 block");
        REQUIRE(QMetaObject::invokeMethod(host.get(), "showCount", Q_ARG(QVariant, false)));
        CHECK_FALSE(editor->property("editorStatsVisible").toBool());
    }
}

TEST_CASE("QML: page tree shortcut toggles visibility and restores focus", "[qml][shortcuts][header-fixes]") {
    zinc::ui::registerQmlTypes();
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    const auto start = main.lastIndexOf("Shortcut {", main.indexOf("sequences: [ShortcutPreferences.focusPageTreeShortcut"));
    REQUIRE(start >= 0);
    const auto end = main.indexOf("\n    }", start);
    const auto shortcut = main.mid(start, end - start + 6);
    // The shortcut calls root.togglePageTreeFocus(); take it and its focus helper from Main.qml too.
    const auto helperFn = [&](const QString& name) {
        const auto m = QRegularExpression(QStringLiteral("    function ") + name + QStringLiteral(R"(\(\) \{[\s\S]*?\n    \})"))
                           .match(main);
        REQUIRE(m.hasMatch());
        return m.captured();
    };
    // Ctrl+E only hides the tree when auto-hide is on, so model that setting locally.
    const auto helpers = helperFn(QStringLiteral("focusInPageTree")) + QLatin1Char('\n') +
                         QString(helperFn(QStringLiteral("togglePageTreeFocus")))
                             .replace(QStringLiteral("GeneralPreferences.autoHidePageTree"),
                                      QStringLiteral("root.autoHideTree"));
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData((QStringLiteral(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root; width: 800; height: 600; visible: true
            property bool isMobile: false
            property bool sidebarCollapsed: true
            property bool shortcutWindowActive: true
            property bool autoHideTree: true
            property int treeFocusCount: 0
            property int editorFocusCount: 0
            function focusActiveEditor() { editorFocusCount++ }
            Item { id: sidebar; Item { id: treeItem; activeFocusOnTab: true } }
            QtObject { id: pageTree; function focusTree() { root.treeFocusCount++; treeItem.forceActiveFocus() } }
    )") + helpers + shortcut + "}").toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/TreeToggle.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    window->requestActivate();
    QTest::qWait(50);
    QTest::keyClick(window, Qt::Key_E, Qt::ControlModifier);
    CHECK_FALSE(host->property("sidebarCollapsed").toBool());
    CHECK(host->property("treeFocusCount").toInt() == 1);
    QTest::keyClick(window, Qt::Key_E, Qt::ControlModifier);
    CHECK(host->property("sidebarCollapsed").toBool());
    CHECK(host->property("editorFocusCount").toInt() == 1);
}

TEST_CASE("QML: parent navigation uses the current hierarchy", "[qml][breadcrumbs]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(main.contains("sequence: ShortcutPreferences.navigateParentShortcut"));
    const auto start = main.indexOf("function navigateToParentPage()");
    REQUIRE(start >= 0);
    const auto end = main.indexOf("function navigateBackInHistory()", start);
    QQmlEngine engine;
    REQUIRE_FALSE(engine.evaluate(R"(
        var selected = "", focused = "";
        var page = {parentId: "parent"};
        var root = {currentPage: {id: "child"}, pageById: () => page,
                    navigateToPage: (id, options) => { selected = id; focused = options ? options.focusTarget : ""; }};
    )").isError());
    REQUIRE_FALSE(engine.evaluate(main.mid(start, end - start)).isError());
    REQUIRE(engine.evaluate("navigateToParentPage(); selected").toString() == "parent");
    REQUIRE(engine.evaluate("focused").toString() == "content");
    REQUIRE(engine.evaluate("selected = ''; page = {parentId: ''}; navigateToParentPage(); selected").toString().isEmpty());
    REQUIRE(engine.evaluate("root.currentPage = null; navigateToParentPage(); selected").toString().isEmpty());
}

TEST_CASE("QML: editor line numbers follow logical lines and the settings toggle", "[qml][editor][line-numbers]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        import "../qml/dialogs/settings" as SettingsPages
        ApplicationWindow {
            width: 600; height: 600; visible: true
            MarkdownEditor { anchors.fill: parent }
            SettingsPages.EditorSettingsPage { visible: false }
            function reset() { EditorPreferences.showLineNumbers = false }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/EditorLines.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "reset"));
    auto* toggle = host->findChild<QObject*>("showLineNumbersSwitch");
    REQUIRE(toggle);
    auto* gutter = host->findChild<QQuickItem*>("markdownLineNumbers");
    REQUIRE(gutter);
    CHECK_FALSE(gutter->isVisible());
    toggle->setProperty("checked", true);
    REQUIRE(QMetaObject::invokeMethod(toggle, "toggled"));
    QTest::qWait(30);
    CHECK(gutter->isVisible());
    auto* text = host->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE(text);
    text->setProperty("text", "one very long logical line " + QString(400, 'x') + "\n\nlast");
    QTest::qWait(30);
    CHECK(gutter->property("lineStarts").toList().size() == 3);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "reset"));
    CHECK_FALSE(gutter->isVisible());
}

TEST_CASE("QML: block line numbers count blocks after edits", "[qml][editor][line-numbers]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            BlockEditor { id: editor; objectName: "editor"; anchors.fill: parent }
            function populate() {
                EditorPreferences.showLineNumbers = true
                editor.loadFromMarkdown("first\n\nsecond")
            }
            function edit() { editor.blocksModel.setProperty(0, "content", "first\ncontinued") }
            function reset() { EditorPreferences.showLineNumbers = false }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/BlockLines.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "populate"));
    QTest::qWait(30);
    auto* editor = host->findChild<QObject*>("editor");
    REQUIRE(editor);
    CHECK(editor->property("blockLineNumbers").toList() == QVariantList{1, 2});
    QVariant blockResult;
    REQUIRE(QMetaObject::invokeMethod(editor, "blockItemAt", Q_RETURN_ARG(QVariant, blockResult), Q_ARG(QVariant, 1)));
    auto* block = blockResult.value<QObject*>();
    REQUIRE(block);
    auto* number = block->findChild<QQuickItem*>("blockLineNumber");
    REQUIRE(number);
    CHECK(number->isVisible());
    CHECK(number->property("text").toString() == "2");
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    for (int width : {360, 800}) {
        window->setWidth(width);
        QTest::qWait(30);
        CHECK(number->mapToScene(QPointF()).x() >= 0);
    }
    REQUIRE(QMetaObject::invokeMethod(host.get(), "edit"));
    QTest::qWait(30);
    CHECK(number->property("text").toString() == "2");
    REQUIRE(QMetaObject::invokeMethod(host.get(), "reset"));
    CHECK_FALSE(number->isVisible());
}

TEST_CASE("QML: block line numbers align with the first text baseline", "[qml][editor][line-numbers]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            BlockEditor { id: editor; objectName: "editor"; anchors.fill: parent }
            function populate() {
                EditorPreferences.showLineNumbers = true
                editor.loadFromMarkdown("# Heading\n\nparagraph " + "wrapping text ".repeat(40))
            }
            function reset() { EditorPreferences.showLineNumbers = false }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/BlockLineAlign.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "populate"));
    QTest::qWait(50);
    auto* editor = host->findChild<QObject*>("editor");
    REQUIRE(editor);
    for (int index : {0, 1}) {
        INFO("block " << index);
        QVariant blockResult;
        REQUIRE(QMetaObject::invokeMethod(editor, "blockItemAt", Q_RETURN_ARG(QVariant, blockResult), Q_ARG(QVariant, index)));
        auto* block = qobject_cast<QQuickItem*>(blockResult.value<QObject*>());
        REQUIRE(block);
        auto* number = block->findChild<QQuickItem*>("blockLineNumber");
        auto* text = qvariant_cast<QQuickItem*>(block->property("displayedTextControl"));
        REQUIRE(number);
        REQUIRE(text);
        const qreal numberBaseline = number->mapToScene(QPointF(0, number->baselineOffset())).y();
        const qreal textBaseline = text->mapToScene(QPointF(0, text->baselineOffset())).y();
        CHECK(std::abs(numberBaseline - textBaseline) <= 1.0);
    }
    REQUIRE(QMetaObject::invokeMethod(host.get(), "reset"));
}
