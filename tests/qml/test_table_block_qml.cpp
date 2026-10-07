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

QQuickItem* findVisualItem(QQuickItem* parent, const QString& name) {
    if (parent->objectName() == name) return parent;
    for (auto* child : parent->childItems()) {
        if (auto* found = findVisualItem(child, name)) return found;
    }
    return nullptr;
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
        "  function headers(page, mode) { EditorPreferences.setTableHeaderMode(page, mode) }\n"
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
    } else if (args.size() == 2) {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result),
                                            Q_ARG(QVariant, args[0]), Q_ARG(QVariant, args[1]));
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
    auto* table = window->activeFocusItem()->parentItem();
    // Locate the table through the focused cell, independent of loader ownership.
    while (table && !table->property("activeRow").isValid()) table = table->parentItem();
    REQUIRE(table);
    QTest::keyClick(window, Qt::Key_PageDown);
    QTest::qWait(30);
    const auto pageRow = table->property("activeRow").toInt();
    REQUIRE(pageRow > 1);
    REQUIRE(pageRow < 23);
    requireFocusedCellVisible();
    QTest::keyClick(window, Qt::Key_PageDown, Qt::ShiftModifier);
    QTest::qWait(30);
    REQUIRE(table->property("selectionTop").toInt() == pageRow);
    REQUIRE(table->property("selectionBottom").toInt() > pageRow);
    requireFocusedCellVisible();
    const auto lowerRow = table->property("activeRow").toInt();
    QTest::keyClick(window, Qt::Key_PageUp);
    QTest::qWait(30);
    REQUIRE(table->property("activeRow").toInt() < lowerRow);
    invoke(table, "selectCell", {0, 0, false});
    QTest::qWait(30);
    auto* margin = findVisualItem(window->contentItem(), "tableMarginContextArea");
    REQUIRE(margin);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier,
                      margin->mapToScene(QPointF(margin->width()/2, 20)).toPoint());
    QTest::qWait(20);
    auto* marginMenu = table->findChild<QObject*>("tableDesignatorsMenu");
    REQUIRE(marginMenu);
    REQUIRE(marginMenu->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(marginMenu, "close"));
    invoke(table, "selectCell", {0, 0, false});
    QTest::qWait(30);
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

    QTest::keyClick(window, Qt::Key_N);
    QTest::keyClick(window, Qt::Key_E);
    QTest::keyClick(window, Qt::Key_W);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "new");
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "A");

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

    auto* columnHandle = findVisualItem(window->contentItem(), QStringLiteral("tableColumnResize_0_0"));
    REQUIRE(columnHandle);
    auto start = columnHandle->mapToScene(QPointF(2, columnHandle->height() / 2)).toPoint();
    const auto originalWidth = invoke(table, "columnWidth", {0}).toReal();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, start + QPoint(45, 0));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(45, 0));
    REQUIRE(invoke(table, "columnWidth", {0}).toReal() == originalWidth + 45);
    QCoreApplication::processEvents();

    auto* rowHandle = findVisualItem(window->contentItem(), QStringLiteral("tableRowResize_0_0"));
    REQUIRE(rowHandle);
    start = rowHandle->mapToScene(QPointF(rowHandle->width() / 2, 2)).toPoint();
    const auto originalHeight = rowHandle->parentItem()->height();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, start + QPoint(0, 30));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(0, 30));
    REQUIRE(invoke(table, "rowHeight", {0}).toReal() == originalHeight + 30);

    invoke(table, "setCellText", {0, 0, "=2+3"});
    invoke(table, "selectCell", {0, 0, false});
    QTest::qWait(20);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "5");
    QTest::keyClick(window, Qt::Key_F2);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "=2+3");
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "=2+3");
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

TEST_CASE("QML: Table formulas evaluate references, arithmetic and SUM safely", "[qml][table][formula]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    table->setProperty("content", R"JSON({"rows":[["2","3","=A1+B1*4"],["5","=SUM(A1:A2)","=SUM(A:A)"],["=SUM(1:1)","=1/0","=C3"]]})JSON");
    REQUIRE(invoke(table.get(), "displayText", {0, 2}).toString() == "14");
    REQUIRE(invoke(table.get(), "displayText", {1, 1}).toString() == "7");
    REQUIRE(invoke(table.get(), "displayText", {1, 2}).toString() == "26");
    REQUIRE(invoke(table.get(), "displayText", {2, 0}).toString() == "19");
    REQUIRE(invoke(table.get(), "displayText", {2, 1}).toString() == "#DIV/0!");
    REQUIRE(invoke(table.get(), "displayText", {2, 2}).toString() == "#CYCLE!");
    invoke(table.get(), "setCellText", {0, 0, "4"});
    REQUIRE(invoke(table.get(), "displayText", {1, 1}).toString() == "9");
    REQUIRE(invoke(table.get(), "cellText", {0, 2}).toString() == "=A1+B1*4");
    const QList<QPair<QString, QString>> expressions{
        {"=SUM(A1:B2, 2)", "23"}, {"=2^3+(-4)/2", "6"},
        {"=Z99", "#REF!"}, {"=SUM(A1:Z99)", "#REF!"},
        {"=A1+", "#ERROR!"}, {"=SUM(A1,B1)", "7"},
        {"=SUM()", "0"}, {"=unknown()", "#ERROR!"},
        {"=sum(A1:A2)", "9"}, {"=SUM(A1:B1)*2", "14"}
    };
    for (const auto& [formula, expected] : expressions) {
        invoke(table.get(), "setCellText", {2, 2, formula});
        REQUIRE(invoke(table.get(), "displayText", {2, 2}).toString() == expected);
    }

}

TEST_CASE("QML: Table dimensions survive content reload", "[qml][table][resize]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    invoke(table.get(), "resizeColumn", {1, 210});
    invoke(table.get(), "resizeRow", {0, 80});
    const auto saved = table->property("content").toString();
    auto restored = createTableBlock(engine);
    restored->setProperty("content", saved);
    REQUIRE(invoke(restored.get(), "columnWidth", {1}).toReal() == 210);
    REQUIRE(invoke(restored.get(), "rowHeight", {0}).toReal() == 80);
}

TEST_CASE("QML: Table headers follow per-page modes", "[qml][table][settings]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    auto other = createTableBlock(engine);
    table->setProperty("pageId", "page-a");
    other->setProperty("pageId", "page-b");
    REQUIRE(table->property("headerSize").toInt() == 0);
    invoke(table.get(), "headers", {"page-a", "always"});
    REQUIRE(table->property("headerSize").toInt() == 32);
    REQUIRE(other->property("headerSize").toInt() == 0);
    invoke(table.get(), "headers", {"page-a", "never"});
    REQUIRE(table->property("headerSize").toInt() == 0);
    invoke(table.get(), "headers", {"page-a", "focus"});
    REQUIRE(table->property("headerSize").toInt() == 0);
    auto* menu = table->findChild<QObject*>("tableDesignatorsMenu");
    REQUIRE(menu);
    auto* always = menu->findChild<QObject*>("tableDesignatorsAlways");
    auto* never = menu->findChild<QObject*>("tableDesignatorsNever");
    auto* focus = menu->findChild<QObject*>("tableDesignatorsFocus");
    REQUIRE(always);
    REQUIRE(never);
    REQUIRE(focus);
    REQUIRE(focus->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(always, "triggered"));
    REQUIRE(table->property("headerSize").toInt() == 32);
    REQUIRE(always->property("checked").toBool());
    REQUIRE_FALSE(focus->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(never, "triggered"));
    REQUIRE(table->property("headerSize").toInt() == 0);
    REQUIRE(never->property("checked").toBool());
    REQUIRE_FALSE(always->property("checked").toBool());
    REQUIRE(other->property("headerSize").toInt() == 0);
}

TEST_CASE("QML: Formula entry selects references without leaving the editing cell", "[qml][table][formula][keyboard][mouse]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        import "qrc:/qt/qml/zinc/qml/components/blocks"
        ApplicationWindow {
            width: 640; height: 480; visible: true
            TableBlock {
                objectName: "table"; width: parent.width
                content: '{"rows":[["1","2","3"],["4","5","6"],["7","8",""]]}'
                onContentEdited: function(value) { content = value }
            }
            TextField { objectName: "outside"; y: 350 }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/FormulaSelection.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* table = host->findChild<QObject*>("table");
    REQUIRE(table);
    invoke(table, "beginEdit", {2, 2, "=SUM()"});
    QTest::qWait(30);
    REQUIRE(table->property("headerSize").toInt() == 32);
    auto* formulaControl = window->activeFocusItem();
    formulaControl->setProperty("cursorPosition", 5);
    const auto click = [&](const QString& name, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        INFO(name.toStdString());
        auto* cell = findVisualItem(window->contentItem(), name);
        REQUIRE(cell);
        QTest::mouseClick(window, Qt::LeftButton, modifiers,
                          cell->mapToScene(QPointF(cell->width()/2, cell->height()/2)).toPoint());
        QTest::qWait(20);
        REQUIRE(window->activeFocusItem() == formulaControl);
    };
    click("tableCell_0_0");
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM(A1)");
    click("tableCell_1_1", Qt::ShiftModifier);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM(A1:B2)");
    click("tableCell_0_2", Qt::ControlModifier);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM(A1:B2,C1)");
    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM(A1:B2,C1:C2)");
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(invoke(table, "displayText", {2, 2}).toString() == "21");
    invoke(table, "beginEdit", {2, 2, "=SUM()"});
    QTest::qWait(20);
    window->activeFocusItem()->setProperty("cursorPosition", 5);
    QTest::keyClick(window, Qt::Key_Up);
    QTest::keyClick(window, Qt::Key_Left, Qt::ShiftModifier);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM(B2:C2)");
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM(A1:B2,C1:C2)");
    invoke(table, "beginEdit", {2, 2, "=SUM( )"});
    QTest::qWait(20);
    formulaControl = window->activeFocusItem();
    click("tableCell_0_0", Qt::ControlModifier);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM( A1)");
    auto* first = findVisualItem(window->contentItem(), "tableCell_0_0");
    auto* last = findVisualItem(window->contentItem(), "tableCell_1_1");
    const auto start = first->mapToScene(QPointF(first->width()/2, first->height()/2)).toPoint();
    const auto end = last->mapToScene(QPointF(last->width()/2, last->height()/2)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, end);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    REQUIRE(invoke(table, "cellText", {2, 2}).toString() == "=SUM( A1:B2)");
    QTest::keyClick(window, Qt::Key_Escape);
    auto* outside = host->findChild<QQuickItem*>("outside");
    REQUIRE(outside);
    outside->forceActiveFocus();
    REQUIRE(table->property("headerSize").toInt() == 0);
}
