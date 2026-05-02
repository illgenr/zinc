#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QStringList>
#include <QUrl>
#include <memory>

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

} // namespace

TEST_CASE("QML: BlockEditorEnterLogic chooses insert-above at cursor 0 with content", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 5, cursorPos: 0, blockType: \"paragraph\", content: \"Hello\" })\n"
        "  property string kind: action.kind\n"
        "  property int insertIndex: action.insertIndex\n"
        "  property string newBlockType: action.newBlockType\n"
        "  property int focusCursorPos: action.focusCursorPos\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicAboveHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("kind").toString() == QStringLiteral("insert"));
    REQUIRE(root->property("insertIndex").toInt() == 5);
    REQUIRE(root->property("newBlockType").toString() == QStringLiteral("paragraph"));
    REQUIRE(root->property("focusCursorPos").toInt() == 0);
}

TEST_CASE("QML: BlockEditorEnterLogic inserts below when cursor not at 0", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 5, cursorPos: 3, blockType: \"paragraph\", content: \"Hello\" })\n"
        "  property int insertIndex: action.insertIndex\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicBelowHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("insertIndex").toInt() == 6);
}

TEST_CASE("QML: BlockEditorEnterLogic converts empty todo to paragraph", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 1, cursorPos: 0, blockType: \"todo\", content: \"\" })\n"
        "  property string kind: action.kind\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicTodoEmptyHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("kind").toString() == QStringLiteral("convertTodoToParagraph"));
}

TEST_CASE("QML: BlockEditorEnterLogic inserts next bulleted item", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 2, cursorPos: 7, blockType: \"bulleted\", content: \"• item\" })\n"
        "  property string kind: action.kind\n"
        "  property int insertIndex: action.insertIndex\n"
        "  property string newBlockType: action.newBlockType\n"
        "  property string initialContent: action.initialContent\n"
        "  property int focusCursorPos: action.focusCursorPos\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicBulletedHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("kind").toString() == QStringLiteral("insert"));
    REQUIRE(root->property("insertIndex").toInt() == 3);
    REQUIRE(root->property("newBlockType").toString() == QStringLiteral("bulleted"));
    REQUIRE(root->property("initialContent").toString() == QStringLiteral("• "));
    REQUIRE(root->property("focusCursorPos").toInt() == 2);
}

TEST_CASE("QML: BlockEditorEnterLogic inserts next numbered item", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 2, cursorPos: 7, blockType: \"paragraph\", content: \"1. item\" })\n"
        "  property string kind: action.kind\n"
        "  property int insertIndex: action.insertIndex\n"
        "  property string newBlockType: action.newBlockType\n"
        "  property string initialContent: action.initialContent\n"
        "  property int focusCursorPos: action.focusCursorPos\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicNumberedHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("kind").toString() == QStringLiteral("insert"));
    REQUIRE(root->property("insertIndex").toInt() == 3);
    REQUIRE(root->property("newBlockType").toString() == QStringLiteral("paragraph"));
    REQUIRE(root->property("initialContent").toString() == QStringLiteral("2. "));
    REQUIRE(root->property("focusCursorPos").toInt() == 3);
}

TEST_CASE("QML: BlockEditorEnterLogic exits empty numbered item", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 2, cursorPos: 3, blockType: \"paragraph\", content: \"2. \" })\n"
        "  property string kind: action.kind\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicNumberedEmptyHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("kind").toString() == QStringLiteral("convertNumberedToParagraph"));
}

TEST_CASE("QML: BlockEditorEnterLogic inserts below for kanban blocks", "[qml][blockeditor][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/BlockEditorEnterLogic.js\" as Logic\n"
        "QtObject {\n"
        "  property var action: Logic.enterAction({ blockIndex: 3, cursorPos: 0, blockType: \"kanban\", content: \"{\\\"columns\\\":[]}\" })\n"
        "  property string kind: action.kind\n"
        "  property int insertIndex: action.insertIndex\n"
        "  property string newBlockType: action.newBlockType\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorEnterLogicKanbanHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->property("kind").toString() == QStringLiteral("insert"));
    REQUIRE(root->property("insertIndex").toInt() == 4);
    REQUIRE(root->property("newBlockType").toString() == QStringLiteral("paragraph"));
}
