#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QStringList>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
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

std::unique_ptr<QObject> createKanbanBlock(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "KanbanBlock {\n"
        "    objectName: \"kanbanBlockRoot\"\n"
        "    width: 900\n"
        "    height: 420\n"
        "    content: '{\"columns\":[{\"title\":\"Todo\",\"cards\":[\"A\",\"B\"]},{\"title\":\"Done\",\"cards\":[\"C\"]}],\"wrapColumns\":true}'\n"
        "    onContentEdited: (newContent) => content = newContent\n"
        "    function doMoveCard() { moveCard(0, 0, 1, -1) }\n"
        "    function doMoveColumnAndDisableWrap() { moveColumn(1, 0); setWrapColumns(false) }\n"
        "    function doRemoveFirstColumn() { removeColumn(0) }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/KanbanBlockHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QJsonObject parseContent(const QObject* root) {
    const auto content = root->property("content").toString();
    const auto doc = QJsonDocument::fromJson(content.toUtf8());
    REQUIRE(doc.isObject());
    return doc.object();
}

} // namespace

TEST_CASE("QML: KanbanBlock moveCard updates serialized content", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool moved = QMetaObject::invokeMethod(
        root.get(),
        "doMoveCard");
    REQUIRE(moved);

    const auto obj = parseContent(root.get());
    REQUIRE(obj.value(QStringLiteral("columns")).isArray());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 2);

    const auto firstCards = cols[0].toObject().value(QStringLiteral("cards")).toArray();
    const auto secondCards = cols[1].toObject().value(QStringLiteral("cards")).toArray();

    REQUIRE(firstCards.size() == 1);
    REQUIRE(firstCards[0].toString() == QStringLiteral("B"));
    REQUIRE(secondCards.size() == 2);
    REQUIRE(secondCards[0].toString() == QStringLiteral("C"));
    REQUIRE(secondCards[1].toString() == QStringLiteral("A"));
}

TEST_CASE("QML: KanbanBlock moveColumn and wrap mode persist to content", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool moved = QMetaObject::invokeMethod(
        root.get(),
        "doMoveColumnAndDisableWrap");
    REQUIRE(moved);

    const auto obj = parseContent(root.get());
    REQUIRE(obj.value(QStringLiteral("wrapColumns")).toBool() == false);

    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 2);
    REQUIRE(cols[0].toObject().value(QStringLiteral("title")).toString() == QStringLiteral("Done"));
    REQUIRE(cols[1].toObject().value(QStringLiteral("title")).toString() == QStringLiteral("Todo"));
}

TEST_CASE("QML: KanbanBlock removeColumn deletes the selected group", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool removed = QMetaObject::invokeMethod(
        root.get(),
        "doRemoveFirstColumn");
    REQUIRE(removed);

    const auto obj = parseContent(root.get());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 1);
    REQUIRE(cols[0].toObject().value(QStringLiteral("title")).toString() == QStringLiteral("Done"));
}
