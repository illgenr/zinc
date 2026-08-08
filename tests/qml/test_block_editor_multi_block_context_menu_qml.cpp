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
    REQUIRE(qml.contains(QStringLiteral("text: \"Cut\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Copy\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Delete\"")));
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
    REQUIRE(qml.contains(QStringLiteral("text: \"Cut\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Copy\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Paste\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Select all\"")));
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
        REQUIRE(qml.contains(QStringLiteral("onLongPressed: function(eventPoint)")));
    }
}

TEST_CASE("QML: block gutter selection stays desktop-only so mobile touch can scroll",
          "[qml][blockeditor][mobile][gutter]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/Block.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("id: selectionGutter")));
    REQUIRE(qml.contains(QStringLiteral("enabled: Qt.platform.os !== \"android\" && Qt.platform.os !== \"ios\"")));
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
