#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QRegularExpression>
#include <QtTest/QTest>
#include <functional>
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

const char* kGroceries =
    R"({"title":"Groceries","columns":["Item","Qty"],"items":[)"
    R"({"done":false,"cells":["Milk","2"]},)"
    R"({"done":false,"cells":["Bread","1"]},)"
    R"({"done":true,"cells":["Eggs","12"]}]})";

std::unique_ptr<QObject> createHost(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        QByteArray(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import zinc\n"
            "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
            "Window {\n"
            "    width: 640; height: 480; visible: true\n"
            "    property alias block: list\n"
            "    property int edits: 0\n"
            "    RecurringListBlock {\n"
            "        id: list\n"
            "        objectName: \"recurringList\"\n"
            "        width: 600\n"
            "        content: '") + kGroceries + QByteArray("'\n"
            "        onContentEdited: (newContent) => { content = newContent; edits++ }\n"
            "    }\n"
            "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/RecurringListHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QObject* blockOf(QObject* host) {
    auto* block = host->findChild<QObject*>(QStringLiteral("recurringList"));
    REQUIRE(block);
    return block;
}

QJsonObject contentOf(QObject* block) {
    const auto doc = QJsonDocument::fromJson(block->property("content").toString().toUtf8());
    REQUIRE(doc.isObject());
    return doc.object();
}

QStringList namesOf(const QJsonObject& list, bool done) {
    QStringList names;
    for (const auto& entry : list.value(QStringLiteral("items")).toArray()) {
        const auto item = entry.toObject();
        if (item.value(QStringLiteral("done")).toBool() == done) {
            names << item.value(QStringLiteral("cells")).toArray().at(0).toString();
        }
    }
    return names;
}

// Repeater delegates are visual children only, so search the item tree rather than QObject children.
QQuickItem* findItem(QQuickItem* item, const QString& name) {
    if (!item) return nullptr;
    if (item->objectName() == name) return item;
    for (auto* child : item->childItems()) {
        if (auto* found = findItem(child, name)) return found;
    }
    return nullptr;
}

QQuickItem* findItem(QObject* host, const QString& name) {
    auto* window = qobject_cast<QQuickWindow*>(host);
    REQUIRE(window);
    return findItem(window->contentItem(), name);
}

QQuickItem* itemNamed(QObject* host, const QString& name) {
    auto* item = findItem(host, name);
    REQUIRE(item);
    return item;
}

void typeText(QQuickWindow* window, const char* text) {
    for (const char* c = text; *c; ++c) QTest::keyClick(window, *c);
}

} // namespace

TEST_CASE("QML: RecurringListBlock checking an item moves it to the top of the checked section",
          "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* block = blockOf(host.get());

    REQUIRE(block->property("activeCount").toInt() == 2);
    REQUIRE(block->property("doneCount").toInt() == 1);

    REQUIRE(QMetaObject::invokeMethod(block, "toggleDone", Q_ARG(QVariant, 0)));
    const auto list = contentOf(block);
    REQUIRE(namesOf(list, false) == QStringList{QStringLiteral("Bread")});
    REQUIRE(namesOf(list, true) == (QStringList{QStringLiteral("Milk"), QStringLiteral("Eggs")}));
    REQUIRE(list.value(QStringLiteral("title")).toString() == QStringLiteral("Groceries"));

    // The checked section renders both items; the unchecked section only Bread.
    REQUIRE(findItem(host.get(), QStringLiteral("recurringListDoneCheck_1")));
    REQUIRE_FALSE(findItem(host.get(), QStringLiteral("recurringListItem_1")));
    REQUIRE(itemNamed(host.get(), QStringLiteral("recurringListItem_0"))->property("text").toString()
            == QStringLiteral("Bread"));
}

TEST_CASE("QML: RecurringListBlock re-adding a checked item keeps its quantity", "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* block = blockOf(host.get());

    QVariant ok;
    REQUIRE(QMetaObject::invokeMethod(block, "submitNewItem", Q_RETURN_ARG(QVariant, ok), Q_ARG(QVariant, QStringLiteral(" eggs "))));
    REQUIRE(ok.toBool());
    auto list = contentOf(block);
    REQUIRE(namesOf(list, false) == (QStringList{QStringLiteral("Milk"), QStringLiteral("Bread"), QStringLiteral("Eggs")}));
    REQUIRE(namesOf(list, true).isEmpty());
    REQUIRE(list.value(QStringLiteral("items")).toArray().at(2).toObject().value(QStringLiteral("cells")).toArray()
            == (QJsonArray{QStringLiteral("Eggs"), QStringLiteral("12")}));

    // An unknown name is appended as a new unchecked item with blank extra columns.
    REQUIRE(QMetaObject::invokeMethod(block, "submitNewItem", Q_RETURN_ARG(QVariant, ok), Q_ARG(QVariant, QStringLiteral("Apples"))));
    list = contentOf(block);
    REQUIRE(list.value(QStringLiteral("items")).toArray().at(3).toObject().value(QStringLiteral("cells")).toArray()
            == (QJsonArray{QStringLiteral("Apples"), QString()}));

    // Blank input is ignored.
    REQUIRE(QMetaObject::invokeMethod(block, "submitNewItem", Q_RETURN_ARG(QVariant, ok), Q_ARG(QVariant, QStringLiteral("  "))));
    REQUIRE_FALSE(ok.toBool());
}

TEST_CASE("QML: RecurringListBlock unchecking restores an item to the end of the list", "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* block = blockOf(host.get());

    auto* restore = itemNamed(host.get(), QStringLiteral("recurringListRestore_0"));
    REQUIRE(QMetaObject::invokeMethod(restore, "clicked"));
    REQUIRE(namesOf(contentOf(block), false)
            == (QStringList{QStringLiteral("Milk"), QStringLiteral("Bread"), QStringLiteral("Eggs")}));
    REQUIRE_FALSE(itemNamed(host.get(), QStringLiteral("recurringListDoneHeader"))->isVisible());
}

TEST_CASE("QML: RecurringListBlock user columns can be added, renamed and removed", "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* block = blockOf(host.get());

    REQUIRE(QMetaObject::invokeMethod(block, "addColumn"));
    auto list = contentOf(block);
    REQUIRE(list.value(QStringLiteral("columns")).toArray().size() == 3);
    for (const auto& entry : list.value(QStringLiteral("items")).toArray()) {
        REQUIRE(entry.toObject().value(QStringLiteral("cells")).toArray().size() == 3);
    }
    QTest::qWait(20);
    REQUIRE(findItem(host.get(), QStringLiteral("recurringListHeader_2")));

    auto* headerQty = itemNamed(host.get(), QStringLiteral("recurringListHeader_1"));
    headerQty->forceActiveFocus();
    headerQty->setProperty("text", QStringLiteral("Amount"));
    REQUIRE(QMetaObject::invokeMethod(headerQty, "textEdited"));
    REQUIRE(QMetaObject::invokeMethod(block, "emitContent"));
    REQUIRE(contentOf(block).value(QStringLiteral("columns")).toArray().at(1).toString() == QStringLiteral("Amount"));

    // The item-name column is permanent; other columns drop their cells too.
    REQUIRE(QMetaObject::invokeMethod(block, "removeColumn", Q_ARG(QVariant, 0)));
    REQUIRE(contentOf(block).value(QStringLiteral("columns")).toArray().size() == 3);
    REQUIRE(QMetaObject::invokeMethod(block, "removeColumn", Q_ARG(QVariant, 1)));
    list = contentOf(block);
    REQUIRE(list.value(QStringLiteral("columns")).toArray()
            == (QJsonArray{QStringLiteral("Item"), QStringLiteral("Column 3")}));
    REQUIRE(list.value(QStringLiteral("items")).toArray().at(0).toObject().value(QStringLiteral("cells")).toArray()
            == (QJsonArray{QStringLiteral("Milk"), QString()}));
}

TEST_CASE("QML: RecurringListBlock Backspace in an empty column title deletes the column",
          "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* block = blockOf(host.get());

    // Backspace only edits a title that still has text.
    auto* headerQty = itemNamed(host.get(), QStringLiteral("recurringListHeader_1"));
    headerQty->forceActiveFocus();
    headerQty->setProperty("cursorPosition", 3);
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(20);
    REQUIRE(contentOf(block).value(QStringLiteral("columns")).toArray().size() == 2);
    REQUIRE(headerQty->property("text").toString() == QStringLiteral("Qt"));

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(20);
    REQUIRE(contentOf(block).value(QStringLiteral("columns")).toArray().size() == 2);
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(30);
    const auto list = contentOf(block);
    REQUIRE(list.value(QStringLiteral("columns")).toArray() == (QJsonArray{QStringLiteral("Item")}));
    REQUIRE(list.value(QStringLiteral("items")).toArray().at(0).toObject().value(QStringLiteral("cells")).toArray()
            == (QJsonArray{QStringLiteral("Milk")}));
    auto* headerItem = itemNamed(host.get(), QStringLiteral("recurringListHeader_0"));
    REQUIRE(headerItem->hasActiveFocus());

    // The first column is permanent, even when its title is empty.
    headerItem->setProperty("text", QString());
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(20);
    REQUIRE(contentOf(block).value(QStringLiteral("columns")).toArray().size() == 1);
}

TEST_CASE("QML: RecurringListBlock focused column titles offer a remove button", "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* block = blockOf(host.get());

    auto* remove = itemNamed(host.get(), QStringLiteral("recurringListRemoveColumn_1"));
    REQUIRE_FALSE(remove->isVisible());
    REQUIRE_FALSE(findItem(host.get(), QStringLiteral("recurringListRemoveColumn_0")));

    itemNamed(host.get(), QStringLiteral("recurringListHeader_0"))->forceActiveFocus();
    QTest::qWait(20);
    REQUIRE_FALSE(remove->isVisible());

    itemNamed(host.get(), QStringLiteral("recurringListHeader_1"))->forceActiveFocus();
    QTest::qWait(20);
    REQUIRE(remove->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      remove->mapToScene(QPointF(remove->width() / 2, remove->height() / 2)).toPoint());
    QTest::qWait(30);
    REQUIRE(contentOf(block).value(QStringLiteral("columns")).toArray() == (QJsonArray{QStringLiteral("Item")}));
}

TEST_CASE("QML: RecurringListBlock keyboard entry adds items and keeps focus for the next one",
          "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* block = blockOf(host.get());

    auto* addField = itemNamed(host.get(), QStringLiteral("recurringListAddField"));
    addField->forceActiveFocus();
    typeText(window, "Coffee");
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(20);

    REQUIRE(namesOf(contentOf(block), false).last() == QStringLiteral("Coffee"));
    REQUIRE(addField->hasActiveFocus());
    REQUIRE(addField->property("text").toString().isEmpty());

    // Typing part of a checked item's name offers it as a re-add suggestion.
    typeText(window, "eg");
    QTest::qWait(20);
    REQUIRE(itemNamed(host.get(), QStringLiteral("recurringListSuggestions"))->isVisible());

    // Enter on an item inserts a fresh row beneath it; Backspace on the empty row removes it again.
    itemNamed(host.get(), QStringLiteral("recurringListItem_0"))->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(30);
    REQUIRE(block->property("activeCount").toInt() == 4);
    auto* inserted = itemNamed(host.get(), QStringLiteral("recurringListItem_1"));
    REQUIRE(inserted->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(30);
    REQUIRE(namesOf(contentOf(block), false)
            == (QStringList{QStringLiteral("Milk"), QStringLiteral("Bread"), QStringLiteral("Coffee")}));
    REQUIRE(itemNamed(host.get(), QStringLiteral("recurringListItem_0"))->hasActiveFocus());
}

TEST_CASE("QML: RecurringListBlock progress label is editable", "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* block = blockOf(host.get());

    // Lists without a saved label read "2 to get" and keep their stored content unchanged.
    REQUIRE(itemNamed(host.get(), QStringLiteral("recurringListProgressCount"))->property("text").toString()
            == QStringLiteral("2"));
    auto* label = itemNamed(host.get(), QStringLiteral("recurringListProgressLabel"));
    REQUIRE(label->property("text").toString() == QStringLiteral("to get"));
    REQUIRE_FALSE(contentOf(block).contains(QStringLiteral("progressLabel")));

    label->forceActiveFocus();
    label->setProperty("text", QStringLiteral("left to buy"));
    REQUIRE(QMetaObject::invokeMethod(label, "textEdited"));
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(20);
    REQUIRE(contentOf(block).value(QStringLiteral("progressLabel")).toString() == QStringLiteral("left to buy"));
    REQUIRE(itemNamed(host.get(), QStringLiteral("recurringListItem_0"))->hasActiveFocus());

    // Restoring the default label drops it from the saved content again.
    label->setProperty("text", QStringLiteral("to get"));
    REQUIRE(QMetaObject::invokeMethod(label, "textEdited"));
    REQUIRE(QMetaObject::invokeMethod(block, "emitContent"));
    REQUIRE_FALSE(contentOf(block).contains(QStringLiteral("progressLabel")));
}

TEST_CASE("QML: RecurringListBlock progress can be hidden from the list menu", "[qml][recurring]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    REQUIRE(QTest::qWaitForWindowExposed(qobject_cast<QQuickWindow*>(host.get())));
    auto* block = blockOf(host.get());
    auto* progress = itemNamed(host.get(), QStringLiteral("recurringListProgress"));
    auto* toggle = block->findChild<QObject*>(QStringLiteral("recurringListProgressToggle"));
    REQUIRE(toggle);

    REQUIRE(progress->isVisible());
    REQUIRE(toggle->property("checked").toBool());

    REQUIRE(QMetaObject::invokeMethod(toggle, "triggered"));
    QTest::qWait(20);
    REQUIRE(contentOf(block).value(QStringLiteral("hideProgress")).toBool());
    REQUIRE_FALSE(progress->isVisible());
    REQUIRE_FALSE(toggle->property("checked").toBool());

    REQUIRE(QMetaObject::invokeMethod(toggle, "triggered"));
    QTest::qWait(20);
    REQUIRE_FALSE(contentOf(block).contains(QStringLiteral("hideProgress")));
    REQUIRE(progress->isVisible());
    REQUIRE(toggle->property("checked").toBool());
}

TEST_CASE("QML: RecurringListBlock undo in the editor restores a deleted column", "[qml][recurring][blockeditor]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        QByteArray(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import zinc\n"
            "ApplicationWindow {\n"
            "    width: 900; height: 700; visible: true\n"
            "    BlockEditor { id: editor; objectName: \"blockEditor\"; anchors.fill: parent }\n"
            "    Component.onCompleted: {\n"
            "        editor.blocksModel.clear()\n"
            "        editor.blocksModel.append({ blockId: \"a\", blockType: \"recurring\", content: '") + kGroceries +
            QByteArray("',\n"
            "            depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
            "    }\n"
            "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/RecurringListUndoHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    QTest::qWait(100);
    auto* blockModel = host->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    const auto listInModel = [&]() {
        QVariantMap row;
        REQUIRE(QMetaObject::invokeMethod(blockModel, "get", Q_RETURN_ARG(QVariantMap, row), Q_ARG(int, 0)));
        return QJsonDocument::fromJson(row.value(QStringLiteral("content")).toString().toUtf8()).object();
    };
    const auto columnsInModel = [&]() { return listInModel().value(QStringLiteral("columns")).toArray(); };

    auto* headerQty = itemNamed(host.get(), QStringLiteral("recurringListHeader_1"));
    headerQty->forceActiveFocus();
    headerQty->setProperty("text", QString());
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(30);
    REQUIRE(columnsInModel() == (QJsonArray{QStringLiteral("Item")}));

    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    QTest::qWait(80);
    REQUIRE(columnsInModel() == (QJsonArray{QStringLiteral("Item"), QStringLiteral("Qty")}));
    REQUIRE(listInModel().value(QStringLiteral("items")).toArray().at(0).toObject().value(QStringLiteral("cells")).toArray()
            == (QJsonArray{QStringLiteral("Milk"), QStringLiteral("2")}));
    REQUIRE(findItem(host.get(), QStringLiteral("recurringListHeader_1")));
}

// TEMP-SCREENSHOT
TEST_CASE("QML: RecurringListBlock fields keep placeholders inline on every style", "[qml][recurring]") {
    // Material (Android) floats placeholderText above filled TextFields; the Basic style hides it instead.
    QFile file(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/RecurringListBlock.qml"));
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto source = QString::fromUtf8(file.readAll());
    REQUIRE(source.contains(QStringLiteral("import QtQuick.Controls.Basic as Basic")));
    REQUIRE(source.count(QStringLiteral("Basic.TextField {")) == 4);
    const QRegularExpression bareTextField(QStringLiteral(R"((^|[^.\w])TextField \{)"));
    REQUIRE_FALSE(source.contains(bareTextField));
}

TEST_CASE("TEMP recurring screenshot", "[.screenshot]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "Window {\n"
        "    width: 1300; height: 520; visible: true\n"
        "    color: ThemeManager.background\n"
        "    Row { x: 24; y: 24; spacing: 40\n"
        "    RecurringListBlock { width: 600\n"
        "        content: '{\"title\":\"Groceries\",\"columns\":[\"Item\",\"Qty\",\"Store\"],\"items\":[{\"done\":false,\"cells\":[\"Oat milk\",\"2\",\"Aldi\"]},{\"done\":false,\"cells\":[\"Sourdough bread\",\"1\",\"Bakery\"]},{\"done\":false,\"cells\":[\"Bananas\",\"6\",\"\"]},{\"done\":true,\"cells\":[\"Eggs\",\"12\",\"Aldi\"]},{\"done\":true,\"cells\":[\"Coffee beans\",\"1 bag\",\"\"]}]}'\n"
        "        onContentEdited: (c) => content = c }\n"
        "    RecurringListBlock { id: second; width: 600\n"
        "        content: '{\"columns\":[\"Item\",\"Qty\"],\"items\":[{\"done\":true,\"cells\":[\"Eggs\",\"12\"]},{\"done\":true,\"cells\":[\"Espresso\",\"1\"]}]}'\n"
        "        onContentEdited: (c) => content = c }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/RecurringShot.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* add = findItem(host.get(), QStringLiteral("recurringListAddField"));
    QQuickItem* fields[2] = {nullptr, nullptr};
    int n = 0;
    std::function<void(QQuickItem*)> walk = [&](QQuickItem* it) {
        if (it->objectName() == QStringLiteral("recurringListAddField") && n < 2) fields[n++] = it;
        for (auto* c : it->childItems()) walk(c);
    };
    walk(window->contentItem());
    (void)add;
    fields[1]->forceActiveFocus();
    typeText(window, "e");
    QTest::qWait(300);
    window->grabWindow().save(qEnvironmentVariable("ZINC_SHOT"));
}
