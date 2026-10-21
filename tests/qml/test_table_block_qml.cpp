#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QClipboard>
#include <QCursor>
#include <QImage>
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
                GeneralPreferences.spellCheckEnabled = true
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
    auto* cellMenu = table->findChild<QObject*>("tableDesignatorsMenu");
    auto* textMenu = root->findChild<QObject*>("textEditContextMenu");
    REQUIRE(cellMenu);
    REQUIRE(textMenu);
    for (const auto key : {Qt::Key_Menu, Qt::Key_F10}) {
        invoke(table, "focusEntry", {false});
        QTest::qWait(20);
        QTest::keyClick(window, key, key == Qt::Key_F10 ? Qt::ShiftModifier : Qt::NoModifier);
        REQUIRE(cellMenu->property("visible").toBool());
        REQUIRE_FALSE(textMenu->property("visible").toBool());
        REQUIRE(QMetaObject::invokeMethod(cellMenu, "close"));
    }
    invoke(table, "beginEdit", {0, 0, "mispeling"});
    QTest::qWait(20);
    auto* editingControl = window->activeFocusItem();
    REQUIRE(editingControl);
    REQUIRE(QMetaObject::invokeMethod(editingControl, "select", Q_ARG(int, 0), Q_ARG(int, 4)));
    for (const auto key : {Qt::Key_Menu, Qt::Key_F10}) {
        QTest::keyClick(window, key, key == Qt::Key_F10 ? Qt::ShiftModifier : Qt::NoModifier);
        REQUIRE(textMenu->property("visible").toBool());
        REQUIRE_FALSE(cellMenu->property("visible").toBool());
        REQUIRE(table->property("editingRow").toInt() == 0);
        auto* spelling = root->findChild<QObject*>("blockSpellingMenu");
        REQUIRE(spelling);
        REQUIRE(spelling->property("textControl").value<QObject*>() == editingControl);
        REQUIRE(spelling->property("word").toMap().value("text").toString() == "mispeling");
        REQUIRE(QMetaObject::invokeMethod(textMenu, "close"));
        editingControl->forceActiveFocus();
    }
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier,
                      editingControl->mapToScene(QPointF(2, 8)).toPoint());
    REQUIRE(textMenu->property("visible").toBool());
    REQUIRE(table->property("editingRow").toInt() == 0);
    REQUIRE(QMetaObject::invokeMethod(editingControl, "select", Q_ARG(int, 0), Q_ARG(int, 4)));
    const auto action = [&](const QString& label) {
        for (auto* child : textMenu->findChildren<QObject*>()) {
            if (child->property("text").toString() == label) return child;
        }
        return static_cast<QObject*>(nullptr);
    };
    auto* copy = action("Copy");
    auto* cut = action("Cut");
    auto* paste = action("Paste");
    REQUIRE(copy);
    REQUIRE(cut);
    REQUIRE(paste);
    REQUIRE(copy->property("enabled").toBool());
    REQUIRE(cut->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(copy, "triggered"));
    REQUIRE(QGuiApplication::clipboard()->text() == "misp");
    REQUIRE(QMetaObject::invokeMethod(cut, "triggered"));
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "eling");
    REQUIRE(QMetaObject::invokeMethod(paste, "triggered"));
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "mispeling");
    auto* spelling = root->findChild<QObject*>("blockSpellingMenu");
    REQUIRE(spelling);
    REQUIRE(spelling->property("enabled").toBool());
    REQUIRE(invoke(spelling, "replaceWord", {"misspelling"}).toBool());
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "misspelling");
    REQUIRE(QMetaObject::invokeMethod(textMenu, "close"));
    invoke(table, "cancelEdit");
    invoke(table, "focusEntry", {false});
    QTest::qWait(20);
    auto* toolbar = root->findChild<QObject*>("blockEditorInlineFormatBar");
    REQUIRE(toolbar);
    REQUIRE(QMetaObject::invokeMethod(toolbar, "bold"));
    REQUIRE_FALSE(invoke(table, "cellRuns", {0, 0}).toList().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(toolbar, "fontSize", Q_ARG(QVariant, 24)));
    REQUIRE_FALSE(invoke(table, "cellRuns", {0, 0}).toList().isEmpty());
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

    table->setProperty("frozenRowCount", 1);
    QCoreApplication::processEvents();
    auto* firstRow = findVisualItem(window->contentItem(), "tableCell_0_0");
    REQUIRE(firstRow);
    REQUIRE(firstRow->mapToItem(viewport, QPointF(0, 0)).y() >= 0);
    REQUIRE(firstRow->mapToItem(viewport, QPointF(0, 0)).y() < viewport->height());
    table->setProperty("frozenRowCount", 0);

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

    auto* columnHeader = findVisualItem(window->contentItem(), "tableColumnHeader_1");
    REQUIRE(columnHeader);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      columnHeader->mapToScene(QPointF(columnHeader->width()/2, 16)).toPoint());
    REQUIRE(table->property("selectionTop").toInt() == 0);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    REQUIRE(table->property("selectionLeft").toInt() == 1);
    REQUIRE(table->property("selectionRight").toInt() == 1);
    auto* rowHeader = findVisualItem(window->contentItem(), "tableRowHeader_1");
    REQUIRE(rowHeader);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      rowHeader->mapToScene(QPointF(16, rowHeader->height()/2)).toPoint());
    REQUIRE(table->property("selectionTop").toInt() == 1);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    REQUIRE(table->property("selectionLeft").toInt() == 0);
    REQUIRE(table->property("selectionRight").toInt() == 2);
    invoke(table, "selectCell", {0, 0, false});
    QTest::qWait(20);

    QTest::keyClick(window, Qt::Key_N);
    QTest::keyClick(window, Qt::Key_E);
    QTest::keyClick(window, Qt::Key_W);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "new");
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "A");

    QTest::keyClick(window, Qt::Key_Return, Qt::ShiftModifier);
    QTest::qWait(20);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "A\n");
    REQUIRE(table->property("editingRow").toInt() == 0);
    QTest::keyClick(window, Qt::Key_B);
    QTest::keyClick(window, Qt::Key_Enter, Qt::ShiftModifier);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "A\nb\n");
    window->activeFocusItem()->setProperty("cursorPosition", 1);
    QTest::keyClick(window, Qt::Key_Return, Qt::ShiftModifier);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "A\n\nb\n");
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
    QTest::mouseMove(window, start);
    QTest::qWait(20);
    REQUIRE(window->cursor().shape() == Qt::SizeHorCursor);
    const auto originalWidth = invoke(table, "columnWidth", {0}).toReal();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, start + QPoint(45, 0));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(45, 0));
    REQUIRE(invoke(table, "columnWidth", {0}).toReal() == originalWidth + 45);
    QCoreApplication::processEvents();

    auto* rowHandle = findVisualItem(window->contentItem(), QStringLiteral("tableRowResize_0_0"));
    REQUIRE(rowHandle);
    start = rowHandle->mapToScene(QPointF(rowHandle->width() / 2, 2)).toPoint();
    QTest::mouseMove(window, start);
    QTest::qWait(20);
    REQUIRE(window->cursor().shape() == Qt::SizeVerCursor);
    const auto originalHeight = rowHandle->parentItem()->height();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, start + QPoint(0, 30));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(0, 30));
    REQUIRE(invoke(table, "rowHeight", {0}).toReal() == originalHeight + 30);

    QTest::qWait(30);
    auto* headerColumnHandle = findVisualItem(window->contentItem(), "tableColumnHeaderResize_0");
    REQUIRE(headerColumnHandle);
    REQUIRE(headerColumnHandle->x() + headerColumnHandle->width()/2 == headerColumnHandle->parentItem()->width());
    start = headerColumnHandle->mapToScene(QPointF(3, 16)).toPoint();
    QTest::mouseMove(window, start);
    QTest::qWait(20);
    REQUIRE(window->cursor().shape() == Qt::SizeHorCursor);
    for (const int offset : {-1, 0, 1}) {
        QTest::mouseMove(window, headerColumnHandle->mapToScene(QPointF(headerColumnHandle->width()/2 + offset, 16)).toPoint());
        QTest::qWait(10);
        REQUIRE(window->cursor().shape() == Qt::SizeHorCursor);
    }
    const auto headerWidth = invoke(table, "columnWidth", {0}).toReal();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    REQUIRE(headerColumnHandle->property("pressed").toBool());
    QTest::mouseMove(window, start + QPoint(25, 0));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(25, 0));
    REQUIRE(invoke(table, "columnWidth", {0}).toReal() == headerWidth + 25);
    QTest::qWait(30);
    start = headerColumnHandle->mapToScene(QPointF(3, 16)).toPoint();
    QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, start);
    REQUIRE(invoke(table, "columnWidth", {0}).toReal() == 60);
    QTest::qWait(30);
    auto* headerRowHandle = findVisualItem(window->contentItem(), "tableRowHeaderResize_0");
    REQUIRE(headerRowHandle);
    REQUIRE(headerRowHandle->y() + headerRowHandle->height()/2 == headerRowHandle->parentItem()->height());
    start = headerRowHandle->mapToScene(QPointF(16, 3)).toPoint();
    QTest::mouseMove(window, start);
    QTest::qWait(20);
    REQUIRE(window->cursor().shape() == Qt::SizeVerCursor);
    for (const int offset : {-1, 0, 1}) {
        QTest::mouseMove(window, headerRowHandle->mapToScene(QPointF(16, headerRowHandle->height()/2 + offset)).toPoint());
        QTest::qWait(10);
        REQUIRE(window->cursor().shape() == Qt::SizeVerCursor);
    }
    const auto headerHeight = invoke(table, "rowHeight", {0}).toReal();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, start + QPoint(0, 20));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(0, 20));
    REQUIRE(invoke(table, "rowHeight", {0}).toReal() == headerHeight + 20);
    QTest::qWait(30);
    start = headerRowHandle->mapToScene(QPointF(16, 3)).toPoint();
    QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, start);
    REQUIRE(invoke(table, "rowHeight", {0}).toReal() == 36);

    invoke(table, "setCellText", {0, 0, "=2+3"});
    invoke(table, "selectCell", {0, 0, false});
    QTest::qWait(20);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "5");
    QTest::keyClick(window, Qt::Key_F2);
    REQUIRE(window->activeFocusItem()->property("text").toString() == "=2+3");
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(invoke(table, "cellText", {0, 0}).toString() == "=2+3");

    invoke(table, "selectCurrentRow");
    QTest::qWait(20);
    auto* selectedCell = findVisualItem(window->contentItem(), "tableCell_0_1");
    REQUIRE(selectedCell);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier,
                      selectedCell->mapToScene(QPointF(30, 20)).toPoint());
    QTest::qWait(20);
    REQUIRE(table->property("selectionRight").toInt() == 2);
    REQUIRE(table->property("selectionLeft").toInt() == 0);
    auto* context = table->findChild<QObject*>("tableDesignatorsMenu");
    REQUIRE(context);
    REQUIRE(context->property("visible").toBool());
    auto* bordersMenu = context->findChild<QObject*>("tableBordersMenu");
    REQUIRE(bordersMenu);
    REQUIRE(bordersMenu->property("count").toInt() == 7);
    auto* none = bordersMenu->findChild<QObject*>("tableBordersNone");
    REQUIRE(none);
    REQUIRE(QMetaObject::invokeMethod(none, "triggered"));
    REQUIRE(invoke(table, "cellBorders", {0, 1}).toInt() == 0);
    auto* edge = findVisualItem(selectedCell, "tableBorder_Top");
    REQUIRE(edge);
    REQUIRE_FALSE(edge->isVisible());
    auto* topBorder = bordersMenu->findChild<QObject*>("tableBordersTop");
    REQUIRE(topBorder);
    // The objectName uses the side's stable key; the text is the translatable label.
    REQUIRE(topBorder->property("text").toString() == QStringLiteral("Top border"));
    REQUIRE_FALSE(topBorder->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(topBorder, "triggered"));
    REQUIRE(topBorder->property("checked").toBool());
    REQUIRE(edge->isVisible());
    REQUIRE(QMetaObject::invokeMethod(context, "close"));
    auto* otherCell = findVisualItem(window->contentItem(), "tableCell_1_2");
    REQUIRE(otherCell);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier,
                      otherCell->mapToScene(QPointF(30, 20)).toPoint());
    REQUIRE(table->property("selectionTop").toInt() == 1);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    REQUIRE(table->property("selectionLeft").toInt() == 2);
    REQUIRE(table->property("selectionRight").toInt() == 2);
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

TEST_CASE("QML: Table formatting and frozen row survive reload", "[qml][table][format][freeze]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    invoke(table.get(), "selectCurrentRow");
    REQUIRE(invoke(table.get(), "formatCells", {QVariantMap{{"type", "bold"}, {"toggle", true}}}).toBool());
    REQUIRE(invoke(table.get(), "cellRuns", {0, 0}).toList().size() > 0);
    REQUIRE(invoke(table.get(), "cellRuns", {0, 1}).toList().size() > 0);
    REQUIRE(invoke(table.get(), "cellRuns", {1, 0}).toList().isEmpty());
    invoke(table.get(), "formatCells", {QVariantMap{{"type", "fontSizePt"}, {"value", 24}}});
    invoke(table.get(), "setCellText", {0, 0, "=2+3"});
    REQUIRE(invoke(table.get(), "displayText", {0, 0}).toString() == "5");
    auto* menu = table->findChild<QObject*>("tableDesignatorsMenu");
    REQUIRE(menu);
    auto* freeze = menu->findChild<QObject*>("tableFreezeRows");
    REQUIRE(freeze);
    REQUIRE(QMetaObject::invokeMethod(freeze, "triggered"));
    REQUIRE(table->property("frozenRowCount").toInt() == 1);
    auto restored = createTableBlock(engine);
    restored->setProperty("content", table->property("content"));
    REQUIRE(restored->property("frozenRowCount").toInt() == 1);
    REQUIRE(invoke(restored.get(), "cellRuns", {0, 1}).toList() == invoke(table.get(), "cellRuns", {0, 1}).toList());
    REQUIRE(invoke(restored.get(), "displayText", {0, 0}).toString() == "5");
}

TEST_CASE("QML: Table formatting handles text selections and empty cells", "[qml][table][format]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    invoke(table.get(), "setCellText", {0, 0, "hello"});
    invoke(table.get(), "beginEdit", {0, 0, "hello"});
    QCoreApplication::processEvents();
    auto* cell = findVisualItem(qobject_cast<QQuickItem*>(table.get()), "tableCell_0_0");
    REQUIRE(cell);
    auto* control = cell->property("control").value<QObject*>();
    REQUIRE(control);
    REQUIRE(QMetaObject::invokeMethod(control, "select", Q_ARG(int, 1), Q_ARG(int, 4)));
    invoke(table.get(), "formatCells", {QVariantMap{{"type", "italic"}, {"toggle", true}}});
    const auto runs = invoke(table.get(), "cellRuns", {0, 0}).toList();
    REQUIRE_FALSE(runs.isEmpty());
    bool foundItalic = false;
    for (const auto& value : runs) {
        const auto run = value.toMap();
        if (!run.value("attrs").toMap().value("italic").toBool()) continue;
        REQUIRE(run.value("start").toInt() == 1);
        REQUIRE(run.value("end").toInt() == 4);
        foundItalic = true;
    }
    REQUIRE(foundItalic);
    REQUIRE(invoke(table.get(), "cellText", {0, 0}).toString() == "hello");
    invoke(table.get(), "commitEdit");
    invoke(table.get(), "beginEdit", {0, 0, "replacement"});
    invoke(table.get(), "cancelEdit");
    REQUIRE(invoke(table.get(), "cellText", {0, 0}).toString() == "hello");
    REQUIRE(invoke(table.get(), "cellRuns", {0, 0}).toList() == runs);
    invoke(table.get(), "selectCell", {1, 0, false});
    invoke(table.get(), "setCellText", {1, 0, ""});
    invoke(table.get(), "formatCells", {QVariantMap{{"type", "bold"}, {"toggle", true}}});
    invoke(table.get(), "beginEdit", {1, 0, "new"});
    REQUIRE_FALSE(invoke(table.get(), "cellRuns", {1, 0}).toList().isEmpty());
}

TEST_CASE("QML: Table borders combine sides and persist across reload", "[qml][table][borders]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    invoke(table.get(), "selectCurrentRow");
    REQUIRE(invoke(table.get(), "setSelectedBorders", {0}).toBool());
    REQUIRE(invoke(table.get(), "cellBorders", {0, 0}).toInt() == 0);
    REQUIRE(invoke(table.get(), "cellBorders", {0, 2}).toInt() == 0);
    // Shared edges agree, so adjacent cells cannot redraw a cleared edge.
    REQUIRE((invoke(table.get(), "cellBorders", {1, 0}).toInt() & 1) == 0);
    invoke(table.get(), "toggleSelectedBorder", {1});
    invoke(table.get(), "toggleSelectedBorder", {8});
    REQUIRE(invoke(table.get(), "cellBorders", {0, 0}).toInt() == 9);
    invoke(table.get(), "toggleSelectedBorder", {1});
    REQUIRE(invoke(table.get(), "cellBorders", {0, 0}).toInt() == 8);
    auto restored = createTableBlock(engine);
    restored->setProperty("content", table->property("content"));
    REQUIRE(invoke(restored.get(), "cellBorders", {0, 0}).toInt() == 8);
    invoke(table.get(), "setSelectedBorders", {15});
    REQUIRE(invoke(table.get(), "cellBorders", {0, 0}).toInt() == 15);
    REQUIRE((invoke(table.get(), "cellBorders", {1, 0}).toInt() & 1) == 1);
}

TEST_CASE("QML: Table autosizing fits content and keeps empty cells compact", "[qml][table][resize]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    invoke(table.get(), "setCellText", {0, 0, "A long heading that should fit without wrapping"});
    invoke(table.get(), "autoSizeColumn", {0});
    const auto fittedWidth = invoke(table.get(), "columnWidth", {0}).toReal();
    REQUIRE(fittedWidth > 250);
    invoke(table.get(), "formatCells", {QVariantMap{{"type", "fontSizePt"}, {"value", 32}}});
    invoke(table.get(), "autoSizeColumn", {0});
    REQUIRE(invoke(table.get(), "columnWidth", {0}).toReal() > fittedWidth);
    invoke(table.get(), "setCellText", {0, 0, ""});
    invoke(table.get(), "setCellText", {1, 0, ""});
    invoke(table.get(), "autoSizeColumn", {0});
    REQUIRE(invoke(table.get(), "columnWidth", {0}).toReal() == 60);
    invoke(table.get(), "setCellText", {0, 1, "first\nsecond\nthird\nfourth"});
    invoke(table.get(), "autoSizeRow", {0});
    const auto fittedHeight = invoke(table.get(), "rowHeight", {0}).toReal();
    REQUIRE(fittedHeight > 60);
    invoke(table.get(), "setCellText", {0, 1, "Text that wraps across multiple lines in a narrow column"});
    invoke(table.get(), "resizeColumn", {1, 60});
    invoke(table.get(), "autoSizeRow", {0});
    const auto wrappedHeight = invoke(table.get(), "rowHeight", {0}).toReal();
    REQUIRE(wrappedHeight > 36);
    invoke(table.get(), "resizeColumn", {1, 500});
    invoke(table.get(), "autoSizeRow", {0});
    REQUIRE(invoke(table.get(), "rowHeight", {0}).toReal() < wrappedHeight);
    invoke(table.get(), "setCellText", {0, 1, ""});
    invoke(table.get(), "autoSizeRow", {0});
    REQUIRE(invoke(table.get(), "rowHeight", {0}).toReal() == 36);
    auto restored = createTableBlock(engine);
    restored->setProperty("content", table->property("content"));
    REQUIRE(invoke(restored.get(), "columnWidth", {0}).toReal() == 60);
    REQUIRE(invoke(restored.get(), "rowHeight", {0}).toReal() == 36);
}

TEST_CASE("QML: Table freezes consecutive selected top rows and reads legacy settings", "[qml][table][freeze]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto table = createTableBlock(engine);
    invoke(table.get(), "selectHeader", {0, -1, false});
    invoke(table.get(), "selectHeader", {1, -1, true});
    REQUIRE(table->property("selectionTop").toInt() == 0);
    REQUIRE(table->property("selectionBottom").toInt() == 1);
    auto* freeze = table->findChild<QObject*>("tableFreezeRows");
    REQUIRE(freeze);
    REQUIRE(freeze->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(freeze, "triggered"));
    REQUIRE(table->property("frozenRowCount").toInt() == 2);
    auto restored = createTableBlock(engine);
    restored->setProperty("content", table->property("content"));
    REQUIRE(restored->property("frozenRowCount").toInt() == 2);
    invoke(restored.get(), "removeLastRow");
    REQUIRE(restored->property("frozenRowCount").toInt() == 1);
    invoke(table.get(), "selectHeader", {1, -1, false});
    REQUIRE_FALSE(freeze->property("enabled").toBool());
    auto* unfreeze = table->findChild<QObject*>("tableUnfreezeRows");
    REQUIRE(unfreeze);
    REQUIRE(QMetaObject::invokeMethod(unfreeze, "triggered"));
    REQUIRE(table->property("frozenRowCount").toInt() == 0);
    restored->setProperty("content", R"JSON({"rows":[["title"],["body"]],"freezeFirstRow":true})JSON");
    REQUIRE(restored->property("frozenRowCount").toInt() == 1);
}

TEST_CASE("QML: Table resizing in the editor keeps cursor, dimensions and scroll stable", "[qml][table][resize][scroll]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 640; height: 400; visible: true
            BlockEditor { id: editor; objectName: "editor"; anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({blockId: "table", blockType: "table",
                    content: JSON.stringify({rows: Array.from({length: 30}, () => ["cell", "cell", "cell"])}),
                    depth: 0, checked: false, collapsed: false, language: "", headingLevel: 0})
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/TableResizeEditor.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> host(component.create());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    auto* editor = host->findChild<QObject*>("editor");
    invoke(editor, "focusDocumentStart");
    QTest::qWait(80);
    auto* table = window->activeFocusItem()->parentItem();
    while (table && !table->property("activeRow").isValid()) table = table->parentItem();
    REQUIRE(table);
    auto* viewport = host->findChild<QQuickItem*>("blockEditorFlickable");
    REQUIRE(viewport);
    invoke(table, "selectCell", {29, 0, false});
    QTest::qWait(50);
    invoke(table, "selectHeader", {0, -1, false});
    invoke(table, "selectHeader", {1, -1, true});
    QTest::qWait(30);
    auto* freeze = table->findChild<QObject*>("tableFreezeRows");
    REQUIRE(freeze);
    REQUIRE(QMetaObject::invokeMethod(freeze, "triggered"));
    invoke(table, "selectCell", {29, 0, false});
    QTest::qWait(50);
    viewport->setProperty("contentY", 250);
    QTest::qWait(30);
    const auto scrollY = viewport->property("contentY").toReal();
    auto* header = findVisualItem(window->contentItem(), "tableColumnHeader_0");
    auto* handle = findVisualItem(window->contentItem(), "tableColumnHeaderResize_0");
    REQUIRE(header);
    REQUIRE(handle);
    REQUIRE(header->mapToItem(viewport, QPointF(0, 0)).y() >= 0);
    REQUIRE(header->mapToItem(viewport, QPointF(0, 0)).y() < viewport->height());
    const auto start = handle->mapToScene(QPointF(3, handle->height()/2)).toPoint();
    QTest::mouseMove(window, start);
    QTest::qWait(20);
    REQUIRE(window->cursor().shape() == Qt::SizeHorCursor);
    const auto originalWidth = invoke(table, "columnWidth", {0}).toReal();
    QTest::mouseMove(window, start + QPoint(-40, 20));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    REQUIRE(invoke(table, "columnWidth", {0}).toReal() == originalWidth);
    for (const int delta : {8, 16, 24}) {
        QTest::mouseMove(window, start + QPoint(delta, 0));
        QTest::qWait(20);
        REQUIRE(invoke(table, "columnWidth", {0}).toReal() == originalWidth + delta);
        REQUIRE(viewport->property("contentY").toReal() == scrollY);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start + QPoint(24, 0));
    QTest::qWait(50);
    REQUIRE(viewport->property("contentY").toReal() == scrollY);
    auto* rowHandle = findVisualItem(window->contentItem(), "tableRowHeaderResize_1");
    REQUIRE(rowHandle);
    const auto rowStart = rowHandle->mapToScene(QPointF(rowHandle->width()/2, 3)).toPoint();
    QTest::mouseMove(window, rowStart);
    QTest::qWait(20);
    REQUIRE(window->cursor().shape() == Qt::SizeVerCursor);
    const auto originalHeight = invoke(table, "rowHeight", {1}).toReal();
    QTest::mouseMove(window, rowStart + QPoint(20, -20));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, rowStart);
    REQUIRE(invoke(table, "rowHeight", {1}).toReal() == originalHeight);
    for (const int delta : {8, 16, 24}) {
        QTest::mouseMove(window, rowStart + QPoint(0, delta));
        QTest::qWait(20);
        REQUIRE(invoke(table, "rowHeight", {1}).toReal() == originalHeight + delta);
        REQUIRE(viewport->property("contentY").toReal() == scrollY);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, rowStart + QPoint(0, 24));
    QTest::qWait(50);
    REQUIRE(viewport->property("contentY").toReal() == scrollY);
    auto* second = findVisualItem(window->contentItem(), "tableCell_1_0");
    REQUIRE(second);
    REQUIRE(second->mapToItem(viewport, QPointF(0, 0)).y() >= header->mapToItem(viewport, QPointF(0, 0)).y() + header->height());
    REQUIRE(second->mapToItem(viewport, QPointF(0, second->height())).y() <= viewport->height());
}

TEST_CASE("QML: Newly frozen selected rows obscure cells scrolling behind them", "[qml][table][freeze][render]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        import "qrc:/qt/qml/zinc/qml/components/blocks"
        ApplicationWindow {
            width: 400; height: 240; visible: true
            QtObject {
                id: testEditor
                property string pageId: ""
                property var tableScrollViewport: pageViewport
                function scheduleEnsureFocusedCursorVisible() {}
            }
            Flickable {
                id: pageViewport; objectName: "pageViewport"
                anchors.fill: parent; clip: true
                contentWidth: width; contentHeight: table.implicitHeight
                TableBlock {
                    id: table; objectName: "table"; width: pageViewport.width
                    editor: testEditor
                    content: JSON.stringify({rows: Array.from({length: 12}, () => ["", ""])})
                    onContentEdited: function(value) { content = value }
                }
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/FrozenTableOpacity.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> host(component.create());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    auto* table = host->findChild<QQuickItem*>("table");
    REQUIRE(table);
    invoke(table, "selectHeader", {0, -1, false});
    invoke(table, "selectHeader", {1, -1, true});
    auto* freeze = table->findChild<QObject*>("tableFreezeRows");
    REQUIRE(freeze);
    REQUIRE(QMetaObject::invokeMethod(freeze, "triggered"));
    QTest::qWait(50);
    auto* viewport = host->findChild<QObject*>("pageViewport");
    REQUIRE(viewport);
    viewport->setProperty("contentY", 140);
    QTest::qWait(50);
    REQUIRE(invoke(table, "isCellSelected", {0, 0}).toBool());
    auto* frozen = findVisualItem(table, "tableCell_0_0");
    auto* behind = findVisualItem(table, "tableCell_4_0");
    REQUIRE(frozen);
    REQUIRE(behind);
    const QRect region(frozen->mapToScene(QPointF(4, 4)).toPoint(),
                       QSize(int(frozen->width()) - 8, int(frozen->height()) - 8));
    REQUIRE(region.intersects(QRect(behind->mapToScene(QPointF(0, 0)).toPoint(),
                                   QSize(int(behind->width()), int(behind->height())))));
    behind->setProperty("color", QColor(Qt::red));
    QTest::qWait(50);
    const auto redBehind = window->grabWindow();
    REQUIRE_FALSE(redBehind.isNull());
    behind->setProperty("color", QColor(Qt::blue));
    QTest::qWait(50);
    const auto blueBehind = window->grabWindow();
    REQUIRE_FALSE(blueBehind.isNull());
    REQUIRE(redBehind.copy(region) == blueBehind.copy(region));
}
