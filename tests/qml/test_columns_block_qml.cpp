#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QStringList>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

std::unique_ptr<QObject> createColumnsBlock(QQmlEngine& engine, const QString& content) {
    QQmlComponent component(&engine);
    const auto json = QString::fromUtf8(
        QJsonDocument(QJsonArray{content}).toJson(QJsonDocument::Compact));
    const auto quotedContent = json.mid(1, json.size() - 2);
    component.setData(
        QStringLiteral(
            "import QtQuick\n"
            "import zinc\n"
            "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
            "ColumnsBlock {\n"
            "  objectName: \"columnsBlock\"\n"
            "  width: 520\n"
            "  content: %1\n"
            "  onContentEdited: function(value) { content = value }\n"
            "  function applyCommand(column, command, start, end) {\n"
            "    return applySlashCommandToColumn(column, command, start, end)\n"
            "  }\n"
            "}\n")
            .arg(quotedContent).toUtf8(),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ColumnsBlockHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QString columnText(QObject* block, int index) {
    const auto doc = QJsonDocument::fromJson(block->property("content").toString().toUtf8());
    REQUIRE(doc.isObject());
    const auto cols = doc.object().value(QStringLiteral("cols")).toArray();
    REQUIRE(index >= 0);
    REQUIRE(index < cols.size());
    return cols[index].toString();
}

void applyCommand(QObject* block, int column, const QVariantMap& command, int start, int end) {
    QVariant applied;
    REQUIRE(QMetaObject::invokeMethod(block,
                                      "applyCommand",
                                      Q_RETURN_ARG(QVariant, applied),
                                      Q_ARG(QVariant, column),
                                      Q_ARG(QVariant, command),
                                      Q_ARG(QVariant, start),
                                      Q_ARG(QVariant, end)));
    REQUIRE(applied.toBool());
}

bool commandsContainType(const QVariant& commands, const QString& type) {
    for (const auto& command : commands.toList()) {
        if (command.toMap().value(QStringLiteral("type")).toString() == type) return true;
    }
    return false;
}

QQuickItem* findQuickItemByObjectName(QQuickItem* item, const QString& name) {
    if (!item) return nullptr;
    if (item->objectName() == name) return item;
    for (QQuickItem* child : item->childItems()) {
        if (auto* found = findQuickItemByObjectName(child, name)) return found;
    }
    return nullptr;
}

} // namespace

TEST_CASE("QML: ColumnsBlock has no resting background and grows with wrapped text", "[qml][columns]") {
    registerTypesOnce();
    QQmlEngine engine;

    auto shortBlock = createColumnsBlock(engine, QStringLiteral(R"({"cols":["Short","Text"]})"));
    auto longBlock = createColumnsBlock(
        engine,
        QStringLiteral(R"({"cols":["This is a deliberately long column value that wraps over several visual lines so the block must grow instead of clipping its editor.","Text"]})"));
    REQUIRE(shortBlock);
    REQUIRE(longBlock);

    QCoreApplication::processEvents();
    REQUIRE(shortBlock->property("defaultBackgroundColor").value<QColor>().alpha() == 0);
    REQUIRE(longBlock->property("implicitHeight").toReal() > shortBlock->property("implicitHeight").toReal());
}

TEST_CASE("QML: ColumnsBlock stacks columns when mobile width cannot fit them", "[qml][columns][mobile]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto block = createColumnsBlock(engine, QStringLiteral(R"({"cols":["One","Two","Three"]})"));
    REQUIRE(block);

    block->setProperty("width", 320);
    QCoreApplication::processEvents();
    REQUIRE(block->property("responsiveColumnCount").toInt() == 1);
}

TEST_CASE("QML: ColumnsBlock applies the supported slash formatting subset", "[qml][columns][slashmenu]") {
    registerTypesOnce();
    QQmlEngine engine;

    SECTION("menu contains only embedded-text formatting commands") {
        auto block = createColumnsBlock(engine, QStringLiteral(R"({"cols":["",""]})"));
        auto* menu = block->findChild<QObject*>(QStringLiteral("columnSlashMenu"));
        REQUIRE(menu);
        const auto commands = menu->property("commands");
        REQUIRE(commandsContainType(commands, QStringLiteral("heading")));
        REQUIRE(commandsContainType(commands, QStringLiteral("bold")));
        REQUIRE(commandsContainType(commands, QStringLiteral("italic")));
        REQUIRE(commandsContainType(commands, QStringLiteral("underline")));
        REQUIRE(commandsContainType(commands, QStringLiteral("strike")));
        REQUIRE(commandsContainType(commands, QStringLiteral("bulleted")));
        REQUIRE(commandsContainType(commands, QStringLiteral("numbered")));
        REQUIRE(commandsContainType(commands, QStringLiteral("todo")));
        REQUIRE_FALSE(commandsContainType(commands, QStringLiteral("image")));
        REQUIRE_FALSE(commandsContainType(commands, QStringLiteral("kanban")));
    }

    SECTION("heading") {
        auto block = createColumnsBlock(engine, QStringLiteral(R"({"cols":["Title /h2",""]})"));
        applyCommand(block.get(), 0, {{QStringLiteral("type"), QStringLiteral("heading")},
                                      {QStringLiteral("level"), 2}}, 6, 9);
        REQUIRE(columnText(block.get(), 0).startsWith(QStringLiteral("## Title")));
    }

    SECTION("bold") {
        auto block = createColumnsBlock(engine, QStringLiteral(R"({"cols":["Important /bold",""]})"));
        applyCommand(block.get(), 0, {{QStringLiteral("type"), QStringLiteral("bold")}}, 10, 15);
        REQUIRE(columnText(block.get(), 0).contains(QStringLiteral("**Important**")));
    }

    SECTION("bulleted and todo") {
        auto bullets = createColumnsBlock(engine, QStringLiteral(R"({"cols":["/bullet",""]})"));
        applyCommand(bullets.get(), 0, {{QStringLiteral("type"), QStringLiteral("bulleted")}}, 0, 7);
        REQUIRE(columnText(bullets.get(), 0) == QStringLiteral("- "));

        auto todo = createColumnsBlock(engine, QStringLiteral(R"({"cols":["/todo",""]})"));
        applyCommand(todo.get(), 0, {{QStringLiteral("type"), QStringLiteral("todo")}}, 0, 5);
        REQUIRE(columnText(todo.get(), 0) == QStringLiteral("- [ ] "));
    }
}

TEST_CASE("QML: ColumnsBlock list render formats inline markdown", "[qml][columns][lists]") {
    registerTypesOnce();
    QQmlEngine engine;

    auto block = createColumnsBlock(
        engine, QStringLiteral(R"({"cols":["- **Bold** item with `code`","Plain"]})"));
    REQUIRE(block);
    QCoreApplication::processEvents();
    auto* cell = findQuickItemByObjectName(qobject_cast<QQuickItem*>(block.get()),
                                           QStringLiteral("columnCell_0"));
    REQUIRE(cell);

    QVariant renderedHtml;
    const bool invoked = QMetaObject::invokeMethod(
        cell,
        "renderHtml",
        Q_RETURN_ARG(QVariant, renderedHtml));
    REQUIRE(invoked);

    const auto html = renderedHtml.toString();
    REQUIRE(html.contains(QStringLiteral("<strong>Bold</strong>")));
    REQUIRE(html.contains(QStringLiteral("<code>code</code>")));
    REQUIRE(html.contains(QStringLiteral("•&nbsp;")));
    REQUIRE(!html.contains(QStringLiteral("**Bold**")));
    REQUIRE(!html.contains(QStringLiteral("<p>")));
}
