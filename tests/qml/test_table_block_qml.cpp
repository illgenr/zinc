#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QQuickItem>
#include <QStringList>
#include <QTest>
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

std::unique_ptr<QObject> createTableBlock(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "TableBlock {\n"
        "  objectName: \"tableBlock\"\n"
        "  width: 600\n"
        "  content: '{\"rows\":[[\"A\",\"B\",\"C\"],[\"1\",\"2\",\"3\"]]}'\n"
        "  onContentEdited: function(value) { content = value }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TableBlockHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QVariant invoke(QObject* object, const char* method, const QVariantList& args = {}) {
    QVariant result;
    bool invoked = false;
    if (args.size() == 3) {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result),
                                            Q_ARG(QVariant, args[0]), Q_ARG(QVariant, args[1]), Q_ARG(QVariant, args[2]));
    } else if (args.size() == 1) {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, args[0]));
    } else {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result));
    }
    REQUIRE(invoked);
    return result;
}

} // namespace

TEST_CASE("QML: Table keyboard navigation reveals cells below the editor viewport", "[qml][table][keyboard][scroll]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 640; height: 360; visible: true
            BlockEditor { id: editor; objectName: "editor"; anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                const rows = Array.from({length: 24}, () => ["cell", "cell", "cell"])
                editor.blocksModel.append({ blockId: "table", blockType: "table",
                    content: JSON.stringify({rows: rows}), depth: 0, checked: false,
                    collapsed: false, language: "", headingLevel: 0 })
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TableScrollHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    window->setWidth(GENERATE(260, 640));
    auto* editor = root->findChild<QObject*>(QStringLiteral("editor"));
    REQUIRE(editor);
    invoke(editor, "focusDocumentStart");
    QTest::qWait(100);
    auto* viewport = root->findChild<QQuickItem*>(QStringLiteral("blockEditorFlickable"));
    REQUIRE(viewport);

    const auto requireFocusedCellVisible = [&] {
        auto* focused = window->activeFocusItem();
        REQUIRE(focused);
        const auto top = focused->mapToItem(viewport, QPointF(0, 0)).y();
        REQUIRE(top >= 0);
        REQUIRE(top + focused->height() <= viewport->height());
    };
    for (int row = 1; row < 24; ++row) {
        QTest::keyClick(window, Qt::Key_Down);
        QTest::qWait(30);
    }
    requireFocusedCellVisible();
    REQUIRE(window->activeFocusItem()->parentItem()->objectName() == QStringLiteral("tableCell_23_0"));
    REQUIRE(viewport->property("contentY").toReal() > 0);

    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(100);
    requireFocusedCellVisible();
    REQUIRE(window->activeFocusItem()->parentItem()->objectName() == QStringLiteral("tableCell_24_0"));

    QTest::keyClick(window, Qt::Key_Home, Qt::ControlModifier);
    QTest::qWait(100);
    requireFocusedCellVisible();
    REQUIRE(window->activeFocusItem()->parentItem()->objectName() == QStringLiteral("tableCell_0_0"));
}

TEST_CASE("QML: TableBlock follows spreadsheet cell navigation defaults", "[qml][table][keyboard]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    REQUIRE(table);

    REQUIRE(table->property("activeRow").toInt() == 0);
    REQUIRE(table->property("activeColumn").toInt() == 0);

    REQUIRE(invoke(table.get(), "moveSelection", {0, 1, false}).toBool());
    REQUIRE(table->property("activeRow").toInt() == 0);
    REQUIRE(table->property("activeColumn").toInt() == 1);

    REQUIRE(invoke(table.get(), "moveSelection", {1, 0, true}).toBool());
    REQUIRE(table->property("selectionTop").toInt() == 0);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    REQUIRE(table->property("selectionLeft").toInt() == 1);
    REQUIRE(table->property("selectionRight").toInt() == 1);

    REQUIRE(invoke(table.get(), "moveTab", {false}).toBool());
    REQUIRE(table->property("activeRow").toInt() == 1);
    REQUIRE(table->property("activeColumn").toInt() == 2);

    REQUIRE(invoke(table.get(), "moveEnter", {true}).toBool());
    REQUIRE(table->property("activeRow").toInt() == 0);
    REQUIRE(table->property("activeColumn").toInt() == 2);
}

TEST_CASE("QML: TableBlock routes real key events through spreadsheet navigation", "[qml][table][keyboard]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "ApplicationWindow {\n"
        "  width: 640; height: 480; visible: true\n"
        "  TableBlock {\n"
        "    id: table; objectName: \"tableBlock\"; width: parent.width\n"
        "    content: '{\"rows\":[[\"A\",\"B\",\"C\"],[\"1\",\"2\",\"3\"]]}'\n"
        "    onContentEdited: function(value) { content = value }\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TableBlockKeyboardHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    auto* table = root->findChild<QObject*>(QStringLiteral("tableBlock"));
    REQUIRE(window);
    REQUIRE(table);

    window->show();
    invoke(table, "focusEntry", {false});
    QTest::qWait(40);

    QTest::keyClick(window, Qt::Key_Right);
    REQUIRE(table->property("activeColumn").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    REQUIRE(table->property("selectionTop").toInt() == 0);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    REQUIRE(table->property("selectionLeft").toInt() == 1);
    REQUIRE(table->property("selectionRight").toInt() == 1);

    invoke(table, "selectCell", {0, 1, false});
    QTest::qWait(20);
    QTest::keyClick(window, Qt::Key_Enter);
    REQUIRE(table->property("activeRow").toInt() == 1);
    REQUIRE(table->property("activeColumn").toInt() == 1);
}

TEST_CASE("QML: TableBlock selects all cells and grows after the final Tab", "[qml][table][keyboard]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    REQUIRE(table);

    invoke(table.get(), "selectAllCells");
    REQUIRE(table->property("selectionTop").toInt() == 0);
    REQUIRE(table->property("selectionLeft").toInt() == 0);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    REQUIRE(table->property("selectionRight").toInt() == 2);

    REQUIRE(invoke(table.get(), "selectCell", {1, 2, false}).toBool());
    REQUIRE(invoke(table.get(), "moveTab", {false}).toBool());
    REQUIRE(table->property("rowCount").toInt() == 3);
    REQUIRE(table->property("activeRow").toInt() == 2);
    REQUIRE(table->property("activeColumn").toInt() == 0);
}

TEST_CASE("QML: TableBlock scrolls horizontally instead of crushing cells on mobile", "[qml][table][mobile]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    REQUIRE(table);

    table->setProperty("width", 260);
    QCoreApplication::processEvents();
    auto* viewport = table->findChild<QObject*>(QStringLiteral("tableViewport"));
    REQUIRE(viewport);
    REQUIRE(viewport->property("contentWidth").toReal() > viewport->property("width").toReal());
}

TEST_CASE("QML: BlockEditor table slash command creates a rectangular table", "[qml][table][slashmenu]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 800; height: 600; visible: false\n"
        "  BlockEditor { id: editor; objectName: \"editor\"; anchors.fill: parent }\n"
        "  Component.onCompleted: {\n"
        "    editor.blocksModel.clear()\n"
        "    editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "    editor.pendingSlashInline = false\n"
        "    editor.pendingSlashBlockIndex = 0\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorTableHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* editor = root->findChild<QObject*>(QStringLiteral("editor"));
    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(editor);
    REQUIRE(menu);
    REQUIRE(model);

    menu->setProperty("currentBlockIndex", 0);
    QVariantMap command{{QStringLiteral("type"), QStringLiteral("table")},
                        {QStringLiteral("rows"), 3},
                        {QStringLiteral("columns"), 3}};
    REQUIRE(QMetaObject::invokeMethod(menu, "commandSelected", Q_ARG(QVariant, command)));

    QVariantMap row;
    REQUIRE(QMetaObject::invokeMethod(model, "get", Q_RETURN_ARG(QVariantMap, row), Q_ARG(int, 0)));
    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("table"));
    const auto rows = QJsonDocument::fromJson(row.value(QStringLiteral("content")).toString().toUtf8())
                          .object().value(QStringLiteral("rows")).toArray();
    REQUIRE(rows.size() == 3);
    REQUIRE(rows[0].toArray().size() == 3);
}
