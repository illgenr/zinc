#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QClipboard>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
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

QString blockContent(QObject* blockModel, int index) {
    QString content;
    const bool invoked = QMetaObject::invokeMethod(blockModel, "blockContent", Q_RETURN_ARG(QString, content), Q_ARG(int, index));
    REQUIRE(invoked);
    return content;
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
        "    function blockTextControl(index) {\n"
        "        const block = editor.blockItemAt(index)\n"
        "        return block && block.textControl ? block.textControl : null\n"
        "    }\n"
        "    function blockSelectionStart(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.selectionStart : -1\n"
        "    }\n"
        "    function blockSelectionEnd(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.selectionEnd : -1\n"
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

std::unique_ptr<QObject> createInlineMarkdownHost(QQmlEngine& engine) {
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
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"heading\", content: \"Review **mission and vision statements**\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 1 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"heading\", content: \"**Financial report**\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 1 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"After\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorInlineMarkdownHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

std::unique_ptr<QObject> createKeyboardSelectionHost(QQmlEngine& engine) {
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
        "    function blockTextControl(index) {\n"
        "        const block = editor.blockItemAt(index)\n"
        "        return block && block.textControl ? block.textControl : null\n"
        "    }\n"
        "    function blockSelectionStart(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.selectionStart : -1\n"
        "    }\n"
        "    function blockSelectionEnd(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.selectionEnd : -1\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.renderBlocksWhenNotFocused = false\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"alpha\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"paragraph\", content: \"middle\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"omega\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(1, 3)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorKeyboardSelectionHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

std::unique_ptr<QObject> createMultilineKeyboardSelectionHost(QQmlEngine& engine, const QString& blockType) {
    QQmlComponent component(&engine);
    const QString qml = QStringLiteral(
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
        "    function blockTextControl(index) {\n"
        "        const block = editor.blockItemAt(index)\n"
        "        return block && block.textControl ? block.textControl : null\n"
        "    }\n"
        "    function blockSelectionStart(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.selectionStart : -1\n"
        "    }\n"
        "    function blockSelectionEnd(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.selectionEnd : -1\n"
        "    }\n"
        "    function blockCursorPosition(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.cursorPosition : -1\n"
        "    }\n"
        "    function blockText(index) {\n"
        "        const tc = blockTextControl(index)\n"
        "        return tc ? tc.text : \"\"\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.renderBlocksWhenNotFocused = false\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"alpha\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"%1\", content: \"one\\ntwo\\nthree\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"omega\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "    }\n"
        "}\n").arg(blockType);
    component.setData(qml.toUtf8(), QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorMultilineKeyboardSelectionHost.qml")));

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
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Cut\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Copy\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Delete\")")));
    REQUIRE(qml.contains(QStringLiteral("function cutCrossBlockSelectionToClipboard()")));
    REQUIRE(qml.contains(QStringLiteral("function deleteCrossBlockSelection()")));
}

TEST_CASE("QML: BlockEditor defines text editing context menu actions", "[qml][blockeditor][contextmenu]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("id: textEditContextMenu")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"textEditContextMenu\"")));
    REQUIRE(qml.contains(QStringLiteral("function openTextContextMenuForBlock")));
    REQUIRE(qml.contains(QStringLiteral("function openTextContextMenuForFocusedBlock")));
    REQUIRE(qml.contains(QStringLiteral("textEditContextMenu.popup")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Cut\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Copy\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Paste\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Select all\")")));
}

TEST_CASE("QML: BlockEditor handles keyboard context menu key", "[qml][blockeditor][contextmenu]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("event.key === Qt.Key_Menu")));
    REQUIRE(qml.contains(QStringLiteral("openTextContextMenuForFocusedBlock()")));
}

TEST_CASE("QML: text block context menus use desktop right click and mobile long press",
          "[qml][blockeditor][contextmenu][mobile]") {
    const QStringList blockFiles = {
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ParagraphBlock.qml"),
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/HeadingBlock.qml"),
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/QuoteBlock.qml"),
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/TodoBlock.qml"),
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ToggleBlock.qml"),
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/CodeBlock.qml"),
    };

    for (const auto& path : blockFiles) {
        const auto qml = readAllText(path);
        INFO(path.toStdString());
        REQUIRE(!qml.isEmpty());
        REQUIRE(qml.contains(QStringLiteral("readonly property bool _mobilePlatform: Qt.platform.os === \"android\" || Qt.platform.os === \"ios\"")));
        REQUIRE(qml.contains(QStringLiteral("enabled: !root._mobilePlatform")));
        REQUIRE(qml.contains(QStringLiteral("acceptedButtons: Qt.RightButton")));
        REQUIRE(qml.contains(QStringLiteral("enabled: root._mobilePlatform")));
        REQUIRE(qml.contains(QStringLiteral("acceptedButtons: Qt.LeftButton")));
        REQUIRE(qml.contains(QStringLiteral("onLongPressed:")));
    }
}

TEST_CASE("QML: block gutter selection stays desktop-only so mobile touch can scroll",
          "[qml][blockeditor][mobile][gutter]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/Block.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("id: selectionGutter")));
    REQUIRE(qml.contains(QStringLiteral("property bool touchPlatform: Qt.platform.os === \"android\" || Qt.platform.os === \"ios\"")));
    REQUIRE(qml.contains(QStringLiteral("enabled: !root.touchPlatform")));
    REQUIRE(qml.contains(QStringLiteral("id: multiSelectContextMenuMouse")));
    REQUIRE(qml.contains(QStringLiteral("acceptedButtons: Qt.RightButton")));
}

TEST_CASE("QML: non-text block context menus avoid mobile right-tap activation",
          "[qml][blockeditor][contextmenu][mobile]") {
    const QStringList blockFiles = {
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ImageBlock.qml"),
        QStringLiteral(":/qt/qml/zinc/qml/components/blocks/KanbanBlock.qml"),
    };

    for (const auto& path : blockFiles) {
        const auto qml = readAllText(path);
        INFO(path.toStdString());
        REQUIRE(!qml.isEmpty());
        REQUIRE(qml.contains(QStringLiteral("readonly property bool _mobilePlatform: Qt.platform.os === \"android\" || Qt.platform.os === \"ios\"")));
        REQUIRE(qml.contains(QStringLiteral("enabled: !root._mobilePlatform")));
        REQUIRE(qml.contains(QStringLiteral("acceptedButtons: Qt.RightButton")));
        REQUIRE(qml.contains(QStringLiteral("enabled: root._mobilePlatform")));
        REQUIRE(qml.contains(QStringLiteral("acceptedButtons: Qt.LeftButton")));
        REQUIRE(qml.contains(QStringLiteral("onLongPressed")));
    }
}

TEST_CASE("QML: BlockEditor copy/paste debug logs are gated by debug-ui", "[qml][blockeditor][clipboard]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("property bool debugUi: Qt.application.arguments.indexOf(\"--debug-ui\") !== -1")));
    REQUIRE(qml.contains(QStringLiteral("function logCopyPaste(eventName, details)")));
    REQUIRE(qml.contains(QStringLiteral("if (!root.debugUi) return")));
    REQUIRE(qml.contains(QStringLiteral("DEBUG_UI: BlockEditor copyPaste")));
    REQUIRE(qml.contains(QStringLiteral("copy:payload")));
    REQUIRE(qml.contains(QStringLiteral("paste:clipboardRead")));
    REQUIRE(qml.contains(QStringLiteral("paste:parsed")));
    REQUIRE(qml.contains(QStringLiteral("paste:complete")));
}

TEST_CASE("QML: BlockEditor copies full inline markdown for reversed block range selection", "[qml][blockeditor][clipboard]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createInlineMarkdownHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    editor->setProperty("selectionAnchorBlockIndex", 2);
    editor->setProperty("selectionFocusBlockIndex", 0);
    editor->setProperty("selectionAnchorPos", 0);
    editor->setProperty("selectionFocusPos", 1000000000);
    const bool applyInvoked = QMetaObject::invokeMethod(editor, "applyCrossBlockSelection");
    REQUIRE(applyInvoked);

    const bool copyInvoked = QMetaObject::invokeMethod(editor, "copyCrossBlockSelectionToClipboard");
    REQUIRE(copyInvoked);

    const auto clipboardText = QGuiApplication::clipboard()->text();
    REQUIRE_FALSE(clipboardText.contains(QStringLiteral("<!-- zinc-blocks v1 -->")));
    REQUIRE(clipboardText.contains(QStringLiteral("# Review **mission and vision statements**")));
    REQUIRE(clipboardText.contains(QStringLiteral("# **Financial report**")));
    REQUIRE_FALSE(clipboardText.contains(QStringLiteral("# **Financial repo\n")));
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

TEST_CASE("QML: BlockEditor text context menu opens for a block text control", "[qml][blockeditor][contextmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* menu = root->findChild<QObject*>(QStringLiteral("textEditContextMenu"));
    REQUIRE(menu);

    QVariant textControl;
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "blockTextControl",
                                      Q_RETURN_ARG(QVariant, textControl),
                                      Q_ARG(QVariant, 1)));
    REQUIRE(textControl.value<QObject*>() != nullptr);

    QVariant opened;
    REQUIRE(QMetaObject::invokeMethod(editor,
                                      "openTextContextMenuForBlock",
                                      Q_RETURN_ARG(QVariant, opened),
                                      Q_ARG(QVariant, 1),
                                      Q_ARG(QVariant, textControl),
                                      Q_ARG(QVariant, 12),
                                      Q_ARG(QVariant, 8)));
    REQUIRE(opened.toBool());
    QTest::qWait(50);

    REQUIRE(menu->property("visible").toBool());
}

TEST_CASE("QML: BlockEditor clears block selection when loading another page",
          "[qml][blockeditor][selection]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(editor->property("hasCrossBlockSelection").toBool());

    QVariant selectionStart;
    QVariant selectionEnd;
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "blockSelectionStart",
                                      Q_RETURN_ARG(QVariant, selectionStart),
                                      Q_ARG(QVariant, 0)));
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "blockSelectionEnd",
                                      Q_RETURN_ARG(QVariant, selectionEnd),
                                      Q_ARG(QVariant, 0)));
    REQUIRE(selectionStart.toInt() != selectionEnd.toInt());

    REQUIRE(QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("page-b"))));
    QTest::qWait(80);

    REQUIRE(editor->property("selectionAnchorBlockIndex").toInt() == -1);
    REQUIRE(editor->property("selectionFocusBlockIndex").toInt() == -1);
    REQUIRE_FALSE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "blockSelectionStart",
                                      Q_RETURN_ARG(QVariant, selectionStart),
                                      Q_ARG(QVariant, 0)));
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "blockSelectionEnd",
                                      Q_RETURN_ARG(QVariant, selectionEnd),
                                      Q_ARG(QVariant, 0)));
    REQUIRE(selectionStart.toInt() == selectionEnd.toInt());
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

TEST_CASE("QML: BlockEditor Ctrl+X cuts multi-selected blocks", "[qml][blockeditor][contextmenu][shortcuts]") {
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

    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window, Qt::Key_X, Qt::ControlModifier);
    QTest::qWait(80);

    REQUIRE(blockModel->property("count").toInt() == 1);
    REQUIRE(blockContent(blockModel, 0) == QStringLiteral("three"));
    REQUIRE(QGuiApplication::clipboard()->text().contains(QStringLiteral("one")));
    REQUIRE(QGuiApplication::clipboard()->text().contains(QStringLiteral("two")));
}

TEST_CASE("QML: BlockEditor Alt+Up and Alt+Down swap focused block", "[qml][blockeditor][shortcuts]") {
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

    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    const bool focused = QMetaObject::invokeMethod(
        editor,
        "focusBlockAt",
        Q_ARG(QVariant, 1),
        Q_ARG(QVariant, 0));
    REQUIRE(focused);
    QTest::qWait(50);

    QTest::keyClick(window, Qt::Key_Down, Qt::AltModifier);
    QTest::qWait(80);

    REQUIRE(blockContent(blockModel, 0) == QStringLiteral("one"));
    REQUIRE(blockContent(blockModel, 1) == QStringLiteral("three"));
    REQUIRE(blockContent(blockModel, 2) == QStringLiteral("two"));

    QTest::keyClick(window, Qt::Key_Up, Qt::AltModifier);
    QTest::qWait(80);

    REQUIRE(blockContent(blockModel, 0) == QStringLiteral("one"));
    REQUIRE(blockContent(blockModel, 1) == QStringLiteral("two"));
    REQUIRE(blockContent(blockModel, 2) == QStringLiteral("three"));
}

TEST_CASE("QML: BlockEditor Backspace key removes multi-selected blocks", "[qml][blockeditor][contextmenu]") {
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

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(80);

    REQUIRE(blockModel->property("count").toInt() == 1);
}

TEST_CASE("QML: BlockEditor first Shift+Up selects within current block before block range selection",
          "[qml][blockeditor][selection]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKeyboardSelectionHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool() == false);

    QVariant selectionStart;
    QVariant selectionEnd;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionStart", Q_RETURN_ARG(QVariant, selectionStart), Q_ARG(QVariant, 1)));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionEnd", Q_RETURN_ARG(QVariant, selectionEnd), Q_ARG(QVariant, 1)));
    REQUIRE(selectionStart.toInt() == 0);
    REQUIRE(selectionEnd.toInt() == 3);

    QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("selectionStartBlockIndex").toInt() == 0);
    REQUIRE(editor->property("selectionEndBlockIndex").toInt() == 1);
}

TEST_CASE("QML: BlockEditor first Shift+Down selects within current block before block range selection",
          "[qml][blockeditor][selection]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createKeyboardSelectionHost(engine);
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool() == false);

    QVariant selectionStart;
    QVariant selectionEnd;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionStart", Q_RETURN_ARG(QVariant, selectionStart), Q_ARG(QVariant, 1)));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionEnd", Q_RETURN_ARG(QVariant, selectionEnd), Q_ARG(QVariant, 1)));
    REQUIRE(selectionStart.toInt() == 3);
    REQUIRE(selectionEnd.toInt() == 6);

    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("selectionStartBlockIndex").toInt() == 1);
    REQUIRE(editor->property("selectionEndBlockIndex").toInt() == 2);
}

TEST_CASE("QML: BlockEditor Shift+Up and Shift+Down select multiline text before block range selection",
          "[qml][blockeditor][selection]") {
    registerTypesOnce();

    const QStringList blockTypes{
        QStringLiteral("paragraph"),
        QStringLiteral("quote"),
        QStringLiteral("code"),
    };

    for (const auto& blockType : blockTypes) {
        QQmlEngine engine;
        auto root = createMultilineKeyboardSelectionHost(engine, blockType);
        REQUIRE(root);

        auto* window = requireWindow(root.get());
        window->show();
        QTest::qWait(150);

        auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
        REQUIRE(editor);

        const bool focusedForUp = QMetaObject::invokeMethod(
            editor,
            "focusBlockAt",
            Q_ARG(QVariant, 1),
            Q_ARG(QVariant, 7));
        REQUIRE(focusedForUp);
        QTest::qWait(50);
        QVariant cursorPosition;
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockCursorPosition", Q_RETURN_ARG(QVariant, cursorPosition), Q_ARG(QVariant, 1)));
        REQUIRE(cursorPosition.toInt() == 7);

        QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
        QTest::qWait(80);

        QVariant selectionStart;
        QVariant selectionEnd;
        QVariant blockText;
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockText", Q_RETURN_ARG(QVariant, blockText), Q_ARG(QVariant, 1)));
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionStart", Q_RETURN_ARG(QVariant, selectionStart), Q_ARG(QVariant, 1)));
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionEnd", Q_RETURN_ARG(QVariant, selectionEnd), Q_ARG(QVariant, 1)));
        INFO("blockType=" << blockType.toStdString());
        INFO("blockText=" << blockText.toString().toStdString());
        REQUIRE(editor->property("hasCrossBlockSelection").toBool() == false);
        REQUIRE(selectionStart.toInt() == 3);
        REQUIRE(selectionEnd.toInt() == 7);

        const bool cleared = QMetaObject::invokeMethod(editor, "clearCrossBlockSelection");
        REQUIRE(cleared);
        const bool focusedForDown = QMetaObject::invokeMethod(
            editor,
            "focusBlockAt",
            Q_ARG(QVariant, 1),
            Q_ARG(QVariant, 4));
        REQUIRE(focusedForDown);
        QTest::qWait(50);
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockCursorPosition", Q_RETURN_ARG(QVariant, cursorPosition), Q_ARG(QVariant, 1)));
        REQUIRE(cursorPosition.toInt() == 4);

        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QTest::qWait(80);

        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionStart", Q_RETURN_ARG(QVariant, selectionStart), Q_ARG(QVariant, 1)));
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockSelectionEnd", Q_RETURN_ARG(QVariant, selectionEnd), Q_ARG(QVariant, 1)));
        REQUIRE(editor->property("hasCrossBlockSelection").toBool() == false);
        REQUIRE(selectionStart.toInt() == 4);
        REQUIRE(selectionEnd.toInt() == 8);
    }
}

TEST_CASE("QML: context menu key navigates all enabled editor commands", "[qml][editor][keyboard-regression]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    REQUIRE(host);
    auto* window = requireWindow(host.get());
    window->requestActivate();
    QTest::qWait(100);
    auto* editor = host->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    QVariant control;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "blockTextControl", Q_RETURN_ARG(QVariant, control), Q_ARG(QVariant, 0)));
    auto* text = qobject_cast<QQuickItem*>(control.value<QObject*>());
    REQUIRE(text);
    text->setProperty("text", "zzzzmispelled");
    text->forceActiveFocus();
    REQUIRE(QMetaObject::invokeMethod(text, "selectAll"));
    QTest::keyClick(window, Qt::Key_Menu);
    QTest::qWait(100);
    auto* menu = editor->findChild<QObject*>(QStringLiteral("textEditContextMenu"));
    REQUIRE(menu);
    REQUIRE(menu->property("visible").toBool());
    QStringList visited;
    for (int i = 0; i < 6; ++i) {
        QTest::keyClick(window, Qt::Key_Down);
        QCoreApplication::processEvents();
        const auto label = window->activeFocusItem()->property("text").toString();
        if (!label.isEmpty()) visited.append(label);
    }
    REQUIRE(visited.contains("Cut"));
    REQUIRE(visited.contains("Copy"));
    REQUIRE(visited.contains("Paste"));
    REQUIRE(visited.contains("Select all"));
    auto* last = window->activeFocusItem();
    QTest::keyClick(window, Qt::Key_Up);
    REQUIRE(window->activeFocusItem() != last);
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE_FALSE(menu->property("visible").toBool());
}

TEST_CASE("QML: hybrid keyboard context menu keeps the word under the cursor", "[qml][editor][keyboard-regression]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    REQUIRE(host);
    auto* window = requireWindow(host.get());
    window->requestActivate();
    QTest::qWait(100);
    auto* editor = host->findChild<QObject*>("blockEditor");
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    QVariant control;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "blockTextControl", Q_RETURN_ARG(QVariant, control), Q_ARG(QVariant, 0)));
    auto* text = qobject_cast<QQuickItem*>(control.value<QObject*>());
    REQUIRE(text);
    text->setProperty("text", "mispell correctly spelled");
    text->setProperty("cursorPosition", 3);
    text->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Menu);
    QTest::qWait(100);
    auto* spelling = editor->findChild<QObject*>("blockSpellingMenu");
    REQUIRE(spelling);
    REQUIRE(text->property("cursorPosition").toInt() == 3);
    REQUIRE(spelling->property("word").toMap().value("text").toString() == "mispell");
    REQUIRE(spelling->property("enabled").toBool());
    bool reachedSpelling = false;
    for (int i = 0; i < 4; ++i) {
        QTest::keyClick(window, Qt::Key_Down);
        reachedSpelling = window->activeFocusItem()->property("text").toString() == "Spelling";
        if (reachedSpelling) break;
    }
    REQUIRE(reachedSpelling);
    QTest::keyClick(window, Qt::Key_Right);
    QTest::qWait(50);
    REQUIRE(spelling->property("visible").toBool());
    QStringList suggestions;
    const auto count = spelling->property("count").toInt();
    for (int i = 0; i < count; ++i) {
        QTest::keyClick(window, Qt::Key_Down);
        suggestions.append(window->activeFocusItem()->property("text").toString());
    }
    REQUIRE(suggestions.contains("Add to dictionary"));
    QTest::keyClick(window, Qt::Key_Left);
    REQUIRE_FALSE(spelling->property("visible").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
}

TEST_CASE("QML: hybrid selection stays visible while its context menu is open", "[qml][editor][menu-selection]") {
    const auto type = GENERATE("paragraph", "heading", "todo", "quote");
    const auto mouse = GENERATE(false, true);
    INFO("Block type: " << type << "; mouse: " << mouse);
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    REQUIRE(host);
    auto* window = requireWindow(host.get());
    window->requestActivate();
    QTest::qWait(100);
    auto* editor = host->findChild<QObject*>("blockEditor");
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    auto* model = editor->property("blocksModel").value<QObject*>();
    REQUIRE(model);
    REQUIRE(QMetaObject::invokeMethod(model, "transformBlock", Q_ARG(int, 0), Q_ARG(QString, type)));
    QTest::qWait(50);
    QVariant control;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "blockTextControl", Q_RETURN_ARG(QVariant, control), Q_ARG(QVariant, 0)));
    auto* text = qobject_cast<QQuickItem*>(control.value<QObject*>());
    REQUIRE(text);
    text->forceActiveFocus();
    REQUIRE(QMetaObject::invokeMethod(text, "selectAll"));
    const auto selected = text->property("selectedText").toString();
    REQUIRE_FALSE(selected.isEmpty());
    if (mouse) {
        const auto point = text->mapToScene(QPointF(6, 6)).toPoint();
        QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, point);
    } else {
        QTest::keyClick(window, Qt::Key_Menu);
    }
    QTest::qWait(100);
    auto* menu = editor->findChild<QObject*>("textEditContextMenu");
    REQUIRE(menu);
    REQUIRE(menu->property("visible").toBool());
    REQUIRE_FALSE(text->hasActiveFocus());
    REQUIRE(text->property("persistentSelection").toBool());
    REQUIRE(text->property("selectedText").toString() == selected);
    REQUIRE(text->isVisible());
    QTest::keyClick(window, Qt::Key_Escape);
}

TEST_CASE("QML: hybrid disabled clipboard actions use muted theme text", "[qml][editor][menu-selection]") {
    const auto themeMode = GENERATE(0, 1);
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine);
    REQUIRE(host);
    QQmlExpression theme(qmlContext(host.get()), host.get(), QString("ThemeManager.setMode(%1)").arg(themeMode));
    theme.evaluate();
    REQUIRE_FALSE(theme.hasError());
    auto* window = requireWindow(host.get());
    window->requestActivate();
    QTest::qWait(100);
    auto* editor = host->findChild<QObject*>("blockEditor");
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    QVariant control;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "blockTextControl", Q_RETURN_ARG(QVariant, control), Q_ARG(QVariant, 0)));
    auto* text = qobject_cast<QQuickItem*>(control.value<QObject*>());
    REQUIRE(text);
    text->forceActiveFocus();
    REQUIRE(QMetaObject::invokeMethod(text, "deselect"));
    QTest::keyClick(window, Qt::Key_Menu);
    QTest::qWait(100);
    auto* menu = editor->findChild<QObject*>("textEditContextMenu");
    REQUIRE(menu);
    QQmlExpression muted(qmlContext(host.get()), host.get(), "ThemeManager.textMuted");
    const auto mutedColor = muted.evaluate().value<QColor>();
    for (const int index : {1, 2}) {
        QQuickItem* action = nullptr;
        REQUIRE(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, action), Q_ARG(int, index)));
        REQUIRE(action);
        REQUIRE_FALSE(action->isEnabled());
        auto* label = action->property("contentItem").value<QObject*>();
        REQUIRE(label);
        INFO("Theme " << themeMode << ", actual " << label->property("color").value<QColor>().name().toStdString()
             << ", expected " << mutedColor.name().toStdString());
        REQUIRE(label->property("color").value<QColor>() == mutedColor);
    }
    QTest::keyClick(window, Qt::Key_Escape);
}

TEST_CASE("QML: text context menu Paste inserts a clipboard image", "[qml][blockeditor][contextmenu][clipboard]") {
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

    QQmlExpression initStore(qmlContext(root.get()), root.get(), QStringLiteral("DataStore.initialize()"));
    initStore.evaluate();

    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    QGuiApplication::clipboard()->setImage(image);

    QMetaObject::invokeMethod(editor, "clearCrossBlockSelection");
    QVariant textControl;
    REQUIRE(QMetaObject::invokeMethod(root.get(),
                                      "blockTextControl",
                                      Q_RETURN_ARG(QVariant, textControl),
                                      Q_ARG(QVariant, 0)));
    QVariant opened;
    REQUIRE(QMetaObject::invokeMethod(editor,
                                      "openTextContextMenuForBlock",
                                      Q_RETURN_ARG(QVariant, opened),
                                      Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, textControl),
                                      Q_ARG(QVariant, 4),
                                      Q_ARG(QVariant, 4)));
    REQUIRE(opened.toBool());

    const bool pasteInvoked = QMetaObject::invokeMethod(editor, "pasteIntoTextContextTarget");
    REQUIRE(pasteInvoked);
    QTest::qWait(50);

    REQUIRE(blockModel->property("count").toInt() == 4);
    QQmlExpression typeAt1(qmlContext(root.get()), root.get(), QStringLiteral("editor.blocksModel.get(1).blockType"));
    CHECK(typeAt1.evaluate().toString() == QStringLiteral("image"));
}

namespace {

std::unique_ptr<QObject> createImageHost(QQmlEngine& engine) {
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
        "    function blockTypeAt(index) { return editor.blocksModel.get(index).blockType }\n"
        "    function blockContentAt(index) { return editor.blocksModel.get(index).content }\n"
        "    function blockTextControl(index) {\n"
        "        const block = editor.blockItemAt(index)\n"
        "        return block && block.textControl ? block.textControl : null\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.renderBlocksWhenNotFocused = false\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"alpha\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"image\", content: '{\"src\":\"file:///nonexistent/zinc-test.png\",\"w\":0,\"h\":0}', depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"omega\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorImageHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QString blockTypeAt(QObject* root, int index) {
    QVariant type;
    REQUIRE(QMetaObject::invokeMethod(root, "blockTypeAt", Q_RETURN_ARG(QVariant, type), Q_ARG(QVariant, index)));
    return type.toString();
}

void selectBlockRange(QObject* editor, int anchor, int focus) {
    editor->setProperty("selectionAnchorBlockIndex", anchor);
    editor->setProperty("selectionFocusBlockIndex", focus);
    editor->setProperty("selectionAnchorPos", 0);
    editor->setProperty("selectionFocusPos", 1000000000);
    REQUIRE(QMetaObject::invokeMethod(editor, "applyCrossBlockSelection"));
}

} // namespace

TEST_CASE("QML: Shift+Down from a focused image block extends a block selection", "[qml][blockeditor][selection][image]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createImageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 1), Q_ARG(QVariant, 0)));
    QTest::qWait(50);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("selectionStartBlockIndex").toInt() == 1);
    REQUIRE(editor->property("selectionEndBlockIndex").toInt() == 2);

    QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
    QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("selectionStartBlockIndex").toInt() == 0);
    REQUIRE(editor->property("selectionEndBlockIndex").toInt() == 1);
}

TEST_CASE("QML: Ctrl+Shift+A selects every block", "[qml][blockeditor][selection][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createImageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 0), Q_ARG(QVariant, 2)));
    QTest::qWait(50);

    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("selectionStartBlockIndex").toInt() == 0);
    REQUIRE(editor->property("selectionEndBlockIndex").toInt() == 2);
}

TEST_CASE("QML: Ctrl+A selects the block text first and every block on the second press",
          "[qml][blockeditor][selection][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createImageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 2), Q_ARG(QVariant, 2)));
    QTest::qWait(50);

    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::qWait(80);

    REQUIRE_FALSE(editor->property("hasCrossBlockSelection").toBool());
    QVariant textControl;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "blockTextControl", Q_RETURN_ARG(QVariant, textControl), Q_ARG(QVariant, 2)));
    auto* tc = textControl.value<QObject*>();
    REQUIRE(tc);
    REQUIRE(tc->property("selectionStart").toInt() == 0);
    REQUIRE(tc->property("selectionEnd").toInt() == 5);

    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::qWait(80);

    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("selectionStartBlockIndex").toInt() == 0);
    REQUIRE(editor->property("selectionEndBlockIndex").toInt() == 2);
}

TEST_CASE("QML: copied blocks paste back as blocks with Ctrl+V and the context menu",
          "[qml][blockeditor][clipboard][image]") {
    registerTypesOnce();

    const bool viaContextMenu = GENERATE(false, true);
    INFO("viaContextMenu=" << viaContextMenu);

    QQmlEngine engine;
    auto root = createImageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);

    selectBlockRange(editor, 0, 1);
    REQUIRE(QMetaObject::invokeMethod(editor, "copyCrossBlockSelectionToClipboard"));
    // External apps still receive clean markdown.
    REQUIRE_FALSE(QGuiApplication::clipboard()->text().contains(QStringLiteral("<!-- zinc-blocks v1 -->")));

    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 2), Q_ARG(QVariant, -1)));
    QTest::qWait(50);

    if (viaContextMenu) {
        QVariant textControl;
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blockTextControl", Q_RETURN_ARG(QVariant, textControl), Q_ARG(QVariant, 2)));
        QVariant opened;
        REQUIRE(QMetaObject::invokeMethod(editor, "openTextContextMenuForBlock", Q_RETURN_ARG(QVariant, opened),
                                          Q_ARG(QVariant, 2), Q_ARG(QVariant, textControl),
                                          Q_ARG(QVariant, 4), Q_ARG(QVariant, 4)));
        REQUIRE(opened.toBool());
        REQUIRE(QMetaObject::invokeMethod(editor, "pasteIntoTextContextTarget"));
    } else {
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
    }
    QTest::qWait(80);

    REQUIRE(blockModel->property("count").toInt() == 5);
    REQUIRE(blockContent(blockModel, 2) == QStringLiteral("omega"));
    REQUIRE(blockTypeAt(root.get(), 3) == QStringLiteral("paragraph"));
    REQUIRE(blockContent(blockModel, 3) == QStringLiteral("alpha"));
    REQUIRE(blockTypeAt(root.get(), 4) == QStringLiteral("image"));
}

TEST_CASE("QML: Ctrl+C copies a block selection while an image block has focus",
          "[qml][blockeditor][clipboard][image]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createImageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    QGuiApplication::clipboard()->setText(QStringLiteral("stale"));
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0)));
    QTest::qWait(50);
    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTest::qWait(80);
    REQUIRE(editor->property("hasCrossBlockSelection").toBool());
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    QTest::qWait(50);

    const auto text = QGuiApplication::clipboard()->text();
    REQUIRE(text.contains(QStringLiteral("alpha")));
    REQUIRE(text.contains(QStringLiteral("zinc-test.png")));
}
