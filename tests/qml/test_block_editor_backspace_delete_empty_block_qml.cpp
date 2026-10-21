#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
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

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

} // namespace

TEST_CASE("QML: Backspace at start of empty non-first block deletes it without crashing",
          "[qml][blockeditor][backspace]") {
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
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Hello\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"b\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.focusBlockAt(1, 0)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorBackspaceDeleteEmptyHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);

    REQUIRE(blockModel->property("count").toInt() == 1);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
}

TEST_CASE("QML: Backspace at start of paragraph merges content into previous block",
          "[qml][blockeditor][backspace]") {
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
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Hello \", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"paragraph\", content: \"world\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(1, 0)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorBackspaceParagraphMergeHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);
    REQUIRE(blockModel->property("count").toInt() == 1);
    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("Hello world"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
}

TEST_CASE("QML: Backspace at start of populated todo block converts it to paragraph",
          "[qml][blockeditor][backspace][todo]") {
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
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Before\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"todo\", content: \"Buy milk\", depth: 0, checked: true, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"After\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(1, 0)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorBackspaceTodoWithContentHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 3);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);

    QVariantMap previousRow;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, previousRow),
        Q_ARG(int, 0));
    REQUIRE(got);
    QVariantMap convertedRow;
    const bool gotConverted = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, convertedRow),
        Q_ARG(int, 1));
    REQUIRE(gotConverted);
    REQUIRE(blockModel->property("count").toInt() == 3);
    REQUIRE(previousRow.value(QStringLiteral("content")).toString() == QStringLiteral("Before"));
    REQUIRE(convertedRow.value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    REQUIRE(convertedRow.value(QStringLiteral("content")).toString() == QStringLiteral("Buy milk"));
    REQUIRE(convertedRow.value(QStringLiteral("checked")).toBool() == false);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == 0);
}

TEST_CASE("QML: Backspace in empty todo block deletes it and keeps cursor in previous block",
          "[qml][blockeditor][backspace][todo]") {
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
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Before\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"todo\", content: \"\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"After\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(1, 0)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorBackspaceEmptyTodoHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 3);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);
    REQUIRE(blockModel->property("count").toInt() == 2);
    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("Before"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
}

TEST_CASE("QML: Backspace in an empty chat prompt deletes the chat block",
          "[qml][blockeditor][backspace][chat]") {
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
        "    BlockEditor { id: editor; objectName: \"blockEditor\"; anchors.fill: parent }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Before\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"chat\", content: \"\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"After\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(1, 0)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorBackspaceEmptyChatHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 3);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);

    REQUIRE(blockModel->property("count").toInt() == 2);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
}
