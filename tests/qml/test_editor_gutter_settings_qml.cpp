#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QTest>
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
    REQUIRE(editorContents.contains(QStringLiteral("Display word count")));
    REQUIRE(editorContents.contains(QStringLiteral("Display character count")));
    REQUIRE(editorContents.contains(QStringLiteral("Display created date/time")));
    REQUIRE(editorContents.contains(QStringLiteral("Display last updated date/time")));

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

TEST_CASE("QML: SettingsDialog exposes jump-to-new-page setting", "[qml][settings][general]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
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
    REQUIRE(generalContents.contains(QStringLiteral("\"Left\", \"Right\"")));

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
    REQUIRE(labels.toString() == "My notebook / Parent / Child");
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
