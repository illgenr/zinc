#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QQuickItem>
#include <QMetaObject>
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

TEST_CASE("QML: BlockEditor Home/End stay in block while Ctrl+Home/Ctrl+End move document",
          "[qml][blockeditor][homeend]") {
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
        "            content: \"First\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"b\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Middle\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"c\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Last\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.focusBlockAt(1, 2)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorHomeEndShortcutsHost.qml")));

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

    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    for (auto key : {Qt::Key_End, Qt::Key_Home}) {
        REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
        REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 1), Q_ARG(QVariant, 2)));
        QTest::qWait(80);
        QTest::keyClick(window, key, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::qWait(120);
        REQUIRE(editor->property("selectionAnchorBlockIndex").toInt() == 1);
        REQUIRE(editor->property("selectionAnchorPos").toInt() == 2);
        REQUIRE(editor->property("selectionFocusBlockIndex").toInt() == (key == Qt::Key_End ? 2 : 0));
        REQUIRE(editor->property("hasCrossBlockSelection").toBool());
        REQUIRE(window->activeFocusItem());
        REQUIRE(window->activeFocusItem()->property("selectedText").toString() == (key == Qt::Key_End ? "Last" : "First"));
    }
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 1), Q_ARG(QVariant, 2)));
    QTest::qWait(80);

    QTest::keyClick(window, Qt::Key_End);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Home);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_End, Qt::ControlModifier);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Home, Qt::ControlModifier);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
}

TEST_CASE("QML: BlockEditor treats keypad-modified arrows as plain block navigation",
          "[qml][blockeditor][arrows]") {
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
        "            content: \"First\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"b\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Second\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.focusBlockAt(0, -1)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorKeypadArrowNavigationHost.qml")));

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

    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);

    QTest::keyClick(window, Qt::Key_Down, Qt::KeypadModifier);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Up, Qt::KeypadModifier);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
}

TEST_CASE("QML: BlockEditor arrow keys move between title and first block",
          "[qml][blockeditor][arrows][title]") {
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
        "        pageTitle: \"Keyboard Flow\"\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"First block\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorTitleArrowNavigationHost.qml")));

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
    auto* titleInput = root->findChild<QObject*>(QStringLiteral("titleInput"));
    REQUIRE(titleInput);
    REQUIRE(QMetaObject::invokeMethod(editor, "focusTitleAtEnd"));
    QTest::qWait(80);
    REQUIRE(titleInput->property("activeFocus").toBool());

    for (auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        QTest::keyClick(window, key);
        QTest::qWait(120);
        REQUIRE_FALSE(titleInput->property("activeFocus").toBool());
        REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
        REQUIRE(window->activeFocusItem()->property("cursorPosition").toInt() == 0);
        REQUIRE(QMetaObject::invokeMethod(editor, "focusTitleAtEnd"));
        QTest::qWait(80);
    }

    QTest::keyClick(window, Qt::Key_Down);
    QTest::qWait(120);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
    REQUIRE_FALSE(titleInput->property("activeFocus").toBool());

    QTest::keyClick(window, Qt::Key_Up);
    QTest::qWait(120);
    REQUIRE(titleInput->property("activeFocus").toBool());
}
