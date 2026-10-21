#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QFile>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) {
        return;
    }
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

QObject* requireObject(QObject* root, const QString& objectName) {
    auto* obj = root->findChild<QObject*>(objectName);
    if (!obj) {
        FAIL(("Missing QObject: " + objectName).toStdString());
        return nullptr;
    }
    return obj;
}

QQuickItem* requireItem(QObject* root, const QString& objectName) {
    auto* item = root->findChild<QQuickItem*>(objectName);
    if (!item) {
        FAIL(("Missing QQuickItem: " + objectName).toStdString());
        return nullptr;
    }
    return item;
}

QQuickItem* findVisualItem(QQuickItem* item, const QString& name) {
    if (item->objectName() == name) return item;
    for (auto* child : item->childItems()) {
        if (auto* found = findVisualItem(child, name)) return found;
    }
    return nullptr;
}

} // namespace

TEST_CASE("QML: Find shows notebook and ancestor paths for duplicate page titles", "[qml][search][paths]") {
    const auto width = GENERATE(320, 800);
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 320; height: 480; visible: true
            SearchDialog { objectName: "searchDialog"; parent: Overlay.overlay }
            Component.onCompleted: {
                DataStore.resetDatabase()
                DataStore.applyNotebookUpdates([{ notebookId: "paths_nb", name: "My notebook", updatedAt: "2026-10-06T00:00:00Z" }])
                DataStore.savePage({ pageId: "paths_parent", notebookId: "paths_nb", title: "Projects", parentId: "", contentMarkdown: "" })
                DataStore.savePage({ pageId: "paths_a", notebookId: "paths_nb", title: "Notes", parentId: "paths_parent", contentMarkdown: "" })
                DataStore.savePageContentMarkdown("paths_a", "needle")
                DataStore.savePage({ pageId: "paths_b", notebookId: "paths_nb", title: "Notes", parentId: "", contentMarkdown: "" })
                DataStore.savePage({ pageId: "paths_unique", notebookId: "paths_nb", title: "Unique", parentId: "", contentMarkdown: "" })
                DataStore.savePageContentMarkdown("paths_unique", "needle")
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/FindPaths.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    root->setProperty("width", width);
    auto* dialog = requireObject(root.get(), QStringLiteral("searchDialog"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "open"));
    auto* field = requireObject(root.get(), QStringLiteral("searchField"));
    field->setProperty("text", QStringLiteral("needle"));
    QTest::qWait(300);
    REQUIRE(requireItem(root.get(), QStringLiteral("resultsList"))->property("count").toInt() == 2);
    auto* content = requireWindow(root.get())->contentItem();
    auto* path = findVisualItem(content, QStringLiteral("pagePath_paths_a"));
    REQUIRE(path);
    REQUIRE(path->property("text").toString() == "My notebook > Projects > Notes");
    REQUIRE(path->isVisible());
    REQUIRE(path->width() > 0);
    REQUIRE(path->height() > 0);
    auto* uniquePath = findVisualItem(content, QStringLiteral("pagePath_paths_unique"));
    REQUIRE(uniquePath);
    REQUIRE(uniquePath->property("text").toString().isEmpty());
    // A rename must remove the now unnecessary disambiguation.
    auto* store = engine.singletonInstance<QObject*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(QMetaObject::invokeMethod(store, "savePage", Q_ARG(QVariantMap,
        (QVariantMap{{"pageId", "paths_b"}, {"title", "Other"}, {"notebookId", "paths_nb"}, {"parentId", ""}, {"contentMarkdown", ""}}))));
    QTest::qWait(300);
    path = findVisualItem(content, QStringLiteral("pagePath_paths_a"));
    REQUIRE(path);
    REQUIRE(path->property("text").toString().isEmpty());
}

TEST_CASE("QML: SearchDialog does not overflow small windows", "[qml]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 320\n"
        "    height: 480\n"
        "    visible: true\n"
        "    SearchDialog {\n"
        "        id: dialog\n"
        "        objectName: \"searchDialog\"\n"
        "        parent: Overlay.overlay\n"
        "        Component.onCompleted: dialog.open()\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SearchDialogSmallHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(100);

    auto* dialog = requireObject(root.get(), QStringLiteral("searchDialog"));
    const auto dialogWidth = dialog->property("width").toReal();
    const auto dialogHeight = dialog->property("height").toReal();

    REQUIRE(dialogWidth > 0.0);
    REQUIRE(dialogHeight > 0.0);
    REQUIRE(dialogWidth <= window->width());
    REQUIRE(dialogHeight <= window->height());
}

TEST_CASE("QML: SearchDialog uses desktop size when possible", "[qml]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    SearchDialog {\n"
        "        id: dialog\n"
        "        objectName: \"searchDialog\"\n"
        "        parent: Overlay.overlay\n"
        "        Component.onCompleted: dialog.open()\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SearchDialogDesktopHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(100);

    auto* dialog = requireObject(root.get(), QStringLiteral("searchDialog"));
    REQUIRE(dialog->property("width").toReal() == 560.0);
    REQUIRE(dialog->property("height").toReal() == 400.0);
}

TEST_CASE("QML: SearchDialog searches titles and content as you type", "[qml]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 420\n"
        "    height: 640\n"
        "    visible: true\n"
        "    Component.onCompleted: {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.savePage({ pageId: \"p1\", title: \"Alpha\", parentId: \"\", contentMarkdown: \"\" })\n"
        "        DataStore.savePageContentMarkdown(\"p1\", \"# SpecialHeading42\\n\\nHello world\")\n"
        "        DataStore.savePage({ pageId: \"p2\", title: \"Beta\", parentId: \"\", contentMarkdown: \"\" })\n"
        "        DataStore.savePageContentMarkdown(\"p2\", \"Zebra stripes\")\n"
        "    }\n"
        "    SearchDialog {\n"
        "        id: dialog\n"
        "        parent: Overlay.overlay\n"
        "        Component.onCompleted: dialog.open()\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SearchDialogSearchHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* searchField = requireObject(root.get(), QStringLiteral("searchField"));
    auto* resultsList = requireItem(root.get(), QStringLiteral("resultsList"));

    searchField->setProperty("text", QStringLiteral("Alpha"));
    QTest::qWait(300);
    REQUIRE(resultsList->property("count").toInt() == 1);

    searchField->setProperty("text", QStringLiteral("world"));
    QTest::qWait(300);
    REQUIRE(resultsList->property("count").toInt() == 1);

    searchField->setProperty("text", QStringLiteral("SpecialHeading42"));
    QTest::qWait(300);
    REQUIRE(resultsList->property("count").toInt() == 1);

    searchField->setProperty("text", QStringLiteral("Zebra"));
    QTest::qWait(300);
    REQUIRE(resultsList->property("count").toInt() == 1);

    searchField->setProperty("text", QStringLiteral("nope"));
    QTest::qWait(300);
    REQUIRE(resultsList->property("count").toInt() == 0);
}

TEST_CASE("QML: Search selection updates editor title state and uses left click", "[qml][search]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(main.contains(QStringLiteral("onResultSelected: function(pageId, blockId, blockIndex) {")));
    REQUIRE(main.contains(QStringLiteral("const page = DataStore ? DataStore.getPage(pageId) : null")));
    REQUIRE(main.contains(QStringLiteral("root.navigateToPage(pageId, {")));
    REQUIRE(main.contains(QStringLiteral("recordHistory: true")));
    REQUIRE(main.contains(QStringLiteral("syncSelection: true")));
    REQUIRE(main.contains(QStringLiteral("openMobileEditor: true")));
    REQUIRE(main.contains(QStringLiteral("root.pendingSearchBlockId = blockId || \"\"")));
    REQUIRE(main.contains(QStringLiteral("blockEditor.focusSearchResult(blockId || \"\", blockIndex)")));
    REQUIRE(main.contains(QStringLiteral("markdownEditor.focusSearchResult(blockIndex)")));
    REQUIRE(main.contains(QStringLiteral("mobileBlockEditor.focusSearchResult(root.pendingSearchBlockId, root.pendingSearchBlockIndex)")));
    REQUIRE(main.contains(QStringLiteral("typeof mobilePageTree !== \"undefined\" && mobilePageTree")));

    const auto dialog = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/SearchDialog.qml"));
    REQUIRE(!dialog.isEmpty());
    REQUIRE(dialog.contains(QStringLiteral("acceptedButtons: Qt.LeftButton")));
    REQUIRE(dialog.contains(QStringLiteral("onPressed: function(mouse) {")));
    REQUIRE(dialog.contains(QStringLiteral("if (mouse.button !== Qt.LeftButton) return")));

    const auto blockEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!blockEditor.isEmpty());
    REQUIRE(blockEditor.contains(QStringLiteral("function focusSearchResult(blockId, blockIndex) {")));
    REQUIRE(blockEditor.contains(QStringLiteral("focusBlockAtDeferred(idx, 0)")));

    const auto markdownEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    REQUIRE(!markdownEditor.isEmpty());
    REQUIRE(markdownEditor.contains(QStringLiteral("function focusSearchResult(blockIndex) {")));
    REQUIRE(markdownEditor.contains(QStringLiteral("focusContentAt(start)")));
}
