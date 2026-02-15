#include <catch2/catch_test_macros.hpp>

#include <QClipboard>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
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

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

std::unique_ptr<QObject> createHost(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 900\n"
        "    height: 700\n"
        "    visible: true\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"one\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"paragraph\", content: \"two\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"three\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.selectionAnchorBlockIndex = 0\n"
        "        editor.selectionFocusBlockIndex = 1\n"
        "        editor.selectionAnchorPos = 0\n"
        "        editor.selectionFocusPos = 100000\n"
        "        editor.applyCrossBlockSelection()\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorMultiBlockContextMenuHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

} // namespace

TEST_CASE("QML: BlockEditor defines multi-block context menu actions", "[qml][blockeditor][contextmenu]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("id: multiBlockContextMenu")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Cut\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Copy\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Delete\"")));
    REQUIRE(qml.contains(QStringLiteral("function cutCrossBlockSelectionToClipboard()")));
    REQUIRE(qml.contains(QStringLiteral("function deleteCrossBlockSelection()")));
}

TEST_CASE("QML: BlockEditor cut/delete remove selected block range", "[qml][blockeditor][contextmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 3);

    const bool cutInvoked = QMetaObject::invokeMethod(editor, "cutCrossBlockSelectionToClipboard");
    REQUIRE(cutInvoked);
    QTest::qWait(50);

    REQUIRE(blockModel->property("count").toInt() == 1);
    REQUIRE(QGuiApplication::clipboard()->text().size() > 0);

    editor->setProperty("selectionAnchorBlockIndex", 0);
    editor->setProperty("selectionFocusBlockIndex", 0);
    editor->setProperty("selectionAnchorPos", 0);
    editor->setProperty("selectionFocusPos", 100000);
    const bool applyInvoked = QMetaObject::invokeMethod(editor, "applyCrossBlockSelection");
    REQUIRE(applyInvoked);

    const bool deleteInvoked = QMetaObject::invokeMethod(editor, "deleteCrossBlockSelection");
    REQUIRE(deleteInvoked);
    QTest::qWait(50);

    // Editor always keeps at least one block.
    REQUIRE(blockModel->property("count").toInt() == 1);
}

TEST_CASE("QML: BlockEditor context menu opens near requested cursor point", "[qml][blockeditor][contextmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* menu = root->findChild<QObject*>(QStringLiteral("multiBlockContextMenu"));
    REQUIRE(menu);

    const int targetX = 180;
    const int targetY = 220;
    const bool invoked = QMetaObject::invokeMethod(
        editor,
        "openCrossBlockContextMenuAt",
        Q_ARG(QVariant, targetX),
        Q_ARG(QVariant, targetY));
    REQUIRE(invoked);
    QTest::qWait(50);

    REQUIRE(menu->property("visible").toBool());

    const int menuX = menu->property("x").toInt();
    const int menuY = menu->property("y").toInt();
    REQUIRE(menuX >= targetX - 24);
    REQUIRE(menuY >= targetY - 24);
}

TEST_CASE("QML: BlockEditor Delete key removes multi-selected blocks", "[qml][blockeditor][contextmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);
    REQUIRE(blockModel->property("count").toInt() == 3);

    const bool focused = QMetaObject::invokeMethod(
        editor,
        "focusBlockAt",
        Q_ARG(QVariant, 1),
        Q_ARG(QVariant, 0));
    REQUIRE(focused);
    QTest::qWait(50);

    editor->setProperty("selectionAnchorBlockIndex", 0);
    editor->setProperty("selectionFocusBlockIndex", 1);
    editor->setProperty("selectionAnchorPos", 0);
    editor->setProperty("selectionFocusPos", 100000);
    const bool applyInvoked = QMetaObject::invokeMethod(editor, "applyCrossBlockSelection");
    REQUIRE(applyInvoked);

    QTest::keyClick(window, Qt::Key_Delete);
    QTest::qWait(80);

    REQUIRE(blockModel->property("count").toInt() == 1);
}
