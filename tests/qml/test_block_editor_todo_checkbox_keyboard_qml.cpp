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

std::unique_ptr<QObject> createTodoKeyboardHost(QQmlEngine& engine) {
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
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Intro\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"todo\", content: \"First\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"todo\", content: \"Second\", depth: 0, checked: true, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"d\", blockType: \"paragraph\", content: \"Break\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"e\", blockType: \"todo\", content: \"Third\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(1, 0)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorTodoCheckboxKeyboardHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    auto root = std::unique_ptr<QObject>(component.create());
    REQUIRE(root);
    return root;
}

} // namespace

TEST_CASE("QML: Todo text arrows can focus checkbox and Space toggles it",
          "[qml][blockeditor][todo][keyboard]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createTodoKeyboardHost(engine);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);

    QTest::keyClick(window, Qt::Key_Left);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() == QStringLiteral("todoCheckbox_1"));

    QTest::keyClick(window, Qt::Key_Space);
    QTest::qWait(80);

    QVariantMap returned;
    REQUIRE(QMetaObject::invokeMethod(blockModel,
                                      "get",
                                      Q_RETURN_ARG(QVariantMap, returned),
                                      Q_ARG(int, 1)));
    REQUIRE(returned.value(QStringLiteral("checked")).toBool());

    QTest::keyClick(window, Qt::Key_Right);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() != QStringLiteral("todoCheckbox_1"));
}

TEST_CASE("QML: Todo checkbox Up and Down move through contiguous todos then blocks",
          "[qml][blockeditor][todo][keyboard]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createTodoKeyboardHost(engine);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    QTest::keyClick(window, Qt::Key_Left);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() == QStringLiteral("todoCheckbox_1"));

    QTest::keyClick(window, Qt::Key_Down);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() == QStringLiteral("todoCheckbox_2"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Up);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() == QStringLiteral("todoCheckbox_1"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Down);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() == QStringLiteral("todoCheckbox_2"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Down);
    QTest::qWait(80);
    REQUIRE(window->activeFocusItem());
    REQUIRE(window->activeFocusItem()->objectName() != QStringLiteral("todoCheckbox_4"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 3);
}

TEST_CASE("QML: Enter twice on a todo creates a todo then converts it to a focused paragraph",
          "[qml][blockeditor][todo][keyboard]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createTodoKeyboardHost(engine);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    const auto rowAt = [blockModel](int index) {
        QVariantMap returned;
        REQUIRE(QMetaObject::invokeMethod(blockModel,
                                          "get",
                                          Q_RETURN_ARG(QVariantMap, returned),
                                          Q_ARG(int, index)));
        return returned;
    };

    QTest::keyClick(window, Qt::Key_End);
    QTest::qWait(50);
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(200);

    REQUIRE(rowAt(2).value(QStringLiteral("blockType")).toString() == QStringLiteral("todo"));
    REQUIRE(rowAt(2).value(QStringLiteral("content")).toString().isEmpty());
    REQUIRE(editor->property("currentBlockIndex").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(200);

    REQUIRE(rowAt(2).value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    REQUIRE(rowAt(2).value(QStringLiteral("blockId")).toString() != QStringLiteral("c"));
    QQuickItem* focused = window->activeFocusItem();
    REQUIRE(focused);
    REQUIRE(focused->inherits("QQuickTextEdit"));
    REQUIRE(editor->property("currentBlockIndex").toInt() == 2);

    QTest::keyClick(window, Qt::Key_X);
    QTest::qWait(80);
    REQUIRE(rowAt(2).value(QStringLiteral("content")).toString() == QStringLiteral("x"));
}
