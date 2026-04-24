#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>
#include <chrono>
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

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 1500) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(10);
    }
    return predicate();
}

} // namespace

TEST_CASE("QML: BlockEditor applies remote refresh while focused when editor is clean", "[qml][sync][mobile]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    id: root\n"
        "    width: 480\n"
        "    height: 640\n"
        "    visible: true\n"
        "    property alias editor: editor\n"
        "    property string firstBlockContent: \"\"\n"
        "    function refreshFirstBlockContent() {\n"
        "        firstBlockContent = editor.blocksModel.count > 0 ? editor.blocksModel.get(0).content : \"\"\n"
        "    }\n"
        "    function applyRemote(markdown, updatedAt) {\n"
        "        DataStore.applyPageUpdates([{\n"
        "            pageId: \"p1\",\n"
        "            title: \"Page\",\n"
        "            parentId: \"\",\n"
        "            depth: 0,\n"
        "            sortOrder: 0,\n"
        "            updatedAt: updatedAt,\n"
        "            contentMarkdown: markdown\n"
        "        }])\n"
        "    }\n"
        "    function markRecentlyEdited() {\n"
        "        editor.lastLocalEditMs = Date.now()\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        DataStore.resetDatabase()\n"
        "        applyRemote(\"Local body\", \"2026-01-01 00:00:00\")\n"
        "        editor.loadPage(\"p1\")\n"
        "        refreshFirstBlockContent()\n"
        "        editor.forceActiveFocus()\n"
        "    }\n"
        "    Connections {\n"
        "        target: editor.blocksModel\n"
        "        function onBlockChanged(index) { if (index === 0) root.refreshFirstBlockContent() }\n"
        "        function onCountChanged() { root.refreshFirstBlockContent() }\n"
        "    }\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorRemoteRefreshFocusedHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    window->show();

    REQUIRE(waitUntil([&]() {
        return root->property("firstBlockContent").toString() == QStringLiteral("Local body");
    }));

    auto* editor = root->property("editor").value<QObject*>();
    REQUIRE(editor);
    REQUIRE(waitUntil([&]() { return editor->property("activeFocus").toBool(); }));

    const bool invoked = QMetaObject::invokeMethod(root.get(),
                                                   "applyRemote",
                                                   Q_ARG(QVariant, QStringLiteral("Remote body")),
                                                   Q_ARG(QVariant, QStringLiteral("2026-01-01 00:00:01")));
    REQUIRE(invoked);

    REQUIRE(waitUntil([&]() {
        return root->property("firstBlockContent").toString() == QStringLiteral("Remote body");
    }));

    REQUIRE(editor->property("activeFocus").toBool());
}

TEST_CASE("QML: BlockEditor flushes deferred remote refresh after realtime grace", "[qml][sync][mobile]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    id: root\n"
        "    width: 480\n"
        "    height: 640\n"
        "    visible: true\n"
        "    property alias editor: editor\n"
        "    property string firstBlockContent: \"\"\n"
        "    function refreshFirstBlockContent() {\n"
        "        firstBlockContent = editor.blocksModel.count > 0 ? editor.blocksModel.get(0).content : \"\"\n"
        "    }\n"
        "    function applyRemote(markdown, updatedAt) {\n"
        "        DataStore.applyPageUpdates([{\n"
        "            pageId: \"p1\",\n"
        "            title: \"Page\",\n"
        "            parentId: \"\",\n"
        "            depth: 0,\n"
        "            sortOrder: 0,\n"
        "            updatedAt: updatedAt,\n"
        "            contentMarkdown: markdown\n"
        "        }])\n"
        "    }\n"
        "    function markRecentlyEdited() {\n"
        "        editor.lastLocalEditMs = Date.now()\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        DataStore.resetDatabase()\n"
        "        applyRemote(\"Local body\", \"2026-01-01 00:00:00\")\n"
        "        editor.loadPage(\"p1\")\n"
        "        refreshFirstBlockContent()\n"
        "        editor.realtimeSyncEnabled = true\n"
        "        editor.forceActiveFocus()\n"
        "    }\n"
        "    Connections {\n"
        "        target: editor.blocksModel\n"
        "        function onBlockChanged(index) { if (index === 0) root.refreshFirstBlockContent() }\n"
        "        function onCountChanged() { root.refreshFirstBlockContent() }\n"
        "    }\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorDeferredRemoteRefreshHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    window->show();

    REQUIRE(waitUntil([&]() {
        return root->property("firstBlockContent").toString() == QStringLiteral("Local body");
    }));

    auto* editor = root->property("editor").value<QObject*>();
    REQUIRE(editor);
    REQUIRE(waitUntil([&]() { return editor->property("activeFocus").toBool(); }));

    REQUIRE(QMetaObject::invokeMethod(root.get(), "markRecentlyEdited"));
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "applyRemote",
                                      Q_ARG(QVariant, QStringLiteral("Remote body")),
                                      Q_ARG(QVariant, QStringLiteral("2026-01-01 00:00:01"))));

    REQUIRE(waitUntil([&]() {
        return root->property("firstBlockContent").toString() == QStringLiteral("Remote body");
    }, 1000));

    REQUIRE(editor->property("activeFocus").toBool());
}
