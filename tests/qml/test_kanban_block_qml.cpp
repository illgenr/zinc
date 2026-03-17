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
        "    function doCtrlSelectTwoCards() {\n"
        "        selectCard(0, 0, false)\n"
        "        selectCard(0, 1, true)\n"
        "        return selectedCardCount()\n"
        "    }\n"
        "    function doMoveSelectedCardsToDone() {\n"
        "        clearCardSelection()\n"
        "        selectCard(0, 0, false)\n"
        "        selectCard(0, 1, true)\n"
        "        moveSelectedCards(1, -1)\n"
        "    }\n"
        "    function doNextCardFromTodoA() {\n"
        "        const next = nextCardPosition(0, 0, false)\n"
        "        return [next.columnIndex, next.cardIndex]\n"
        "    }\n"
        "    function doPrevCardFromDoneC() {\n"
        "        const prev = nextCardPosition(1, 0, true)\n"
        "        return [prev.columnIndex, prev.cardIndex]\n"
        "    }\n"
        "    function doRenameBoard() {\n"
        "        updateBoardName(\"Sprint Board\")\n"
        "        emitContent()\n"
        "    }\n"
        "    function doMoveSingleCardRight() {\n"
        "        selectCard(0, 1, false)\n"
        "        return moveCardToAdjacentColumn(0, 1, 1)\n"
        "    }\n"
        "    function doMoveSelectedCardsRight() {\n"
        "        clearCardSelection()\n"
        "        selectCard(0, 0, false)\n"
        "        selectCard(0, 1, true)\n"
        "        return moveCardToAdjacentColumn(0, 0, 1)\n"
        "    }\n"
        "    function doMoveCardRightTwice() {\n"
        "        setBoard([\n"
        "            { title: \"Todo\", cards: [\"A\"] },\n"
        "            { title: \"Doing\", cards: [] },\n"
        "            { title: \"Done\", cards: [] }\n"
        "        ])\n"
        "        selectCard(0, 0, false)\n"
        "        let next = moveCardToAdjacentColumn(0, 0, 1)\n"
        "        next = moveCardToAdjacentColumn(next.columnIndex, next.cardIndex, 1)\n"
        "        return [next.columnIndex, next.cardIndex]\n"
        "    }\n"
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

TEST_CASE("QML: KanbanBlock Ctrl-select tracks multiple cards", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    QVariant selectedCount;
    const bool invoked = QMetaObject::invokeMethod(
        root.get(),
        "doCtrlSelectTwoCards",
        Q_RETURN_ARG(QVariant, selectedCount));
    REQUIRE(invoked);
    REQUIRE(selectedCount.toInt() == 2);
}

TEST_CASE("QML: KanbanBlock moveSelectedCards preserves selected order", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool moved = QMetaObject::invokeMethod(root.get(), "doMoveSelectedCardsToDone");
    REQUIRE(moved);

    const auto obj = parseContent(root.get());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 2);

    const auto todoCards = cols[0].toObject().value(QStringLiteral("cards")).toArray();
    const auto doneCards = cols[1].toObject().value(QStringLiteral("cards")).toArray();

    REQUIRE(todoCards.size() == 0);
    REQUIRE(doneCards.size() == 3);
    REQUIRE(doneCards[0].toString() == QStringLiteral("C"));
    REQUIRE(doneCards[1].toString() == QStringLiteral("A"));
    REQUIRE(doneCards[2].toString() == QStringLiteral("B"));
}

TEST_CASE("QML: KanbanBlock nextCardPosition supports tab and reverse-tab traversal", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    QVariant nextPos;
    const bool hasNext = QMetaObject::invokeMethod(
        root.get(),
        "doNextCardFromTodoA",
        Q_RETURN_ARG(QVariant, nextPos));
    REQUIRE(hasNext);
    const auto nextList = nextPos.toList();
    REQUIRE(nextList.size() == 2);
    REQUIRE(nextList[0].toInt() == 0);
    REQUIRE(nextList[1].toInt() == 1);

    QVariant prevPos;
    const bool hasPrev = QMetaObject::invokeMethod(
        root.get(),
        "doPrevCardFromDoneC",
        Q_RETURN_ARG(QVariant, prevPos));
    REQUIRE(hasPrev);
    const auto prevList = prevPos.toList();
    REQUIRE(prevList.size() == 2);
    REQUIRE(prevList[0].toInt() == 0);
    REQUIRE(prevList[1].toInt() == 1);
}

TEST_CASE("QML: KanbanBlock persists editable board name", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool renamed = QMetaObject::invokeMethod(root.get(), "doRenameBoard");
    REQUIRE(renamed);

    const auto obj = parseContent(root.get());
    REQUIRE(obj.value(QStringLiteral("name")).toString() == QStringLiteral("Sprint Board"));
}

TEST_CASE("QML: KanbanBlock moveCardToAdjacentColumn moves one card to the right", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool moved = QMetaObject::invokeMethod(root.get(), "doMoveSingleCardRight");
    REQUIRE(moved);

    const auto obj = parseContent(root.get());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 2);
    const auto todoCards = cols[0].toObject().value(QStringLiteral("cards")).toArray();
    const auto doneCards = cols[1].toObject().value(QStringLiteral("cards")).toArray();
    REQUIRE(todoCards.size() == 1);
    REQUIRE(todoCards[0].toString() == QStringLiteral("A"));
    REQUIRE(doneCards.size() == 2);
    REQUIRE(doneCards[0].toString() == QStringLiteral("C"));
    REQUIRE(doneCards[1].toString() == QStringLiteral("B"));
}

TEST_CASE("QML: KanbanBlock moveCardToAdjacentColumn moves selected cards as a group", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    const bool moved = QMetaObject::invokeMethod(root.get(), "doMoveSelectedCardsRight");
    REQUIRE(moved);

    const auto obj = parseContent(root.get());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 2);
    const auto todoCards = cols[0].toObject().value(QStringLiteral("cards")).toArray();
    const auto doneCards = cols[1].toObject().value(QStringLiteral("cards")).toArray();
    REQUIRE(todoCards.size() == 0);
    REQUIRE(doneCards.size() == 3);
    REQUIRE(doneCards[0].toString() == QStringLiteral("C"));
    REQUIRE(doneCards[1].toString() == QStringLiteral("A"));
    REQUIRE(doneCards[2].toString() == QStringLiteral("B"));
}

TEST_CASE("QML: KanbanBlock moveCardToAdjacentColumn supports repeated right moves", "[qml][kanban]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKanbanBlock(engine);
    REQUIRE(root);

    QVariant pos;
    const bool moved = QMetaObject::invokeMethod(
        root.get(),
        "doMoveCardRightTwice",
        Q_RETURN_ARG(QVariant, pos));
    REQUIRE(moved);
    const auto p = pos.toList();
    REQUIRE(p.size() == 2);
    REQUIRE(p[0].toInt() == 2);
    REQUIRE(p[1].toInt() == 0);

    const auto obj = parseContent(root.get());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() == 3);
    REQUIRE(cols[0].toObject().value(QStringLiteral("cards")).toArray().size() == 0);
    REQUIRE(cols[1].toObject().value(QStringLiteral("cards")).toArray().size() == 0);
    const auto doneCards = cols[2].toObject().value(QStringLiteral("cards")).toArray();
    REQUIRE(doneCards.size() == 1);
    REQUIRE(doneCards[0].toString() == QStringLiteral("A"));
}
