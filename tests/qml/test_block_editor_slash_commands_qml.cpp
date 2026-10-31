#include <catch2/catch_test_macros.hpp>

#include <QDate>
#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <functional>
#include <memory>

#include "ui/DataStore.hpp"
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

TEST_CASE("QML: BlockEditor bulleted slash command seeds a list item", "[qml][blockeditor][slashmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashBulletedHost.qml")));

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
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);

    REQUIRE(blockModel->property("count").toInt() == 1);

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    editor->setProperty("pendingSlashReplaceStart", 0);
    editor->setProperty("pendingSlashReplaceEnd", 0);
    slashMenu->setProperty("currentBlockIndex", 0);

    QVariantMap command;
    command.insert(QStringLiteral("type"), QStringLiteral("bulleted"));
    command.insert(QStringLiteral("label"), QStringLiteral("Bulleted list"));

    const bool fired = QMetaObject::invokeMethod(
        slashMenu,
        "commandSelected",
        Q_ARG(QVariant, command));
    REQUIRE(fired);
    QTest::qWait(80);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("bulleted"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("- "));
}

TEST_CASE("QML: BlockEditor numbered slash command seeds an ordered item", "[qml][blockeditor][slashmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashNumberedHost.qml")));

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
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    editor->setProperty("pendingSlashReplaceStart", 0);
    editor->setProperty("pendingSlashReplaceEnd", 0);
    slashMenu->setProperty("currentBlockIndex", 0);

    QVariantMap command;
    command.insert(QStringLiteral("type"), QStringLiteral("numbered"));
    command.insert(QStringLiteral("label"), QStringLiteral("Numbered list"));

    const bool fired = QMetaObject::invokeMethod(
        slashMenu,
        "commandSelected",
        Q_ARG(QVariant, command));
    REQUIRE(fired);
    QTest::qWait(80);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("1. "));
}

TEST_CASE("QML: BlockEditor kanban slash command seeds default board JSON", "[qml][blockeditor][slashmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashKanbanHost.qml")));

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
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);

    REQUIRE(blockModel->property("count").toInt() == 1);

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    editor->setProperty("pendingSlashReplaceStart", 0);
    editor->setProperty("pendingSlashReplaceEnd", 0);
    slashMenu->setProperty("currentBlockIndex", 0);

    QVariantMap command;
    command.insert(QStringLiteral("type"), QStringLiteral("kanban"));
    command.insert(QStringLiteral("label"), QStringLiteral("Kanban"));

    const bool fired = QMetaObject::invokeMethod(
        slashMenu,
        "commandSelected",
        Q_ARG(QVariant, command));
    REQUIRE(fired);
    QTest::qWait(80);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("kanban"));
    const auto doc = QJsonDocument::fromJson(row.value(QStringLiteral("content")).toString().toUtf8());
    REQUIRE(doc.isObject());
    const auto obj = doc.object();
    REQUIRE(obj.value(QStringLiteral("columns")).isArray());
    const auto cols = obj.value(QStringLiteral("columns")).toArray();
    REQUIRE(cols.size() >= 3);
}

TEST_CASE("QML: BlockEditor recurring list slash command creates an empty list with a Qty column", "[qml][blockeditor][slashmenu][recurring]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashRecurringHost.qml")));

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
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);

    REQUIRE(blockModel->property("count").toInt() == 1);

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    editor->setProperty("pendingSlashReplaceStart", 0);
    editor->setProperty("pendingSlashReplaceEnd", 0);
    slashMenu->setProperty("currentBlockIndex", 0);

    QVariantMap command;
    command.insert(QStringLiteral("type"), QStringLiteral("recurring"));
    command.insert(QStringLiteral("label"), QStringLiteral("Recurring List"));

    const bool fired = QMetaObject::invokeMethod(
        slashMenu,
        "commandSelected",
        Q_ARG(QVariant, command));
    REQUIRE(fired);
    QTest::qWait(80);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("recurring"));
    const auto doc = QJsonDocument::fromJson(row.value(QStringLiteral("content")).toString().toUtf8());
    REQUIRE(doc.isObject());
    REQUIRE(doc.object().value(QStringLiteral("columns")).toArray()
            == (QJsonArray{QStringLiteral("Item"), QStringLiteral("Qty")}));
    REQUIRE(doc.object().value(QStringLiteral("items")).toArray().isEmpty());

    // The new list takes focus in its add-item field, ready for typing.
    QTest::qWait(80);
    auto* quickWindow = qobject_cast<QQuickWindow*>(window);
    REQUIRE(quickWindow);
    REQUIRE(quickWindow->activeFocusItem());
    REQUIRE(quickWindow->activeFocusItem()->objectName() == QStringLiteral("recurringListAddField"));
}

TEST_CASE("QML: BlockEditor chat slash command creates a chat block", "[qml][blockeditor][slashmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashChatHost.qml")));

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
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    editor->setProperty("pendingSlashReplaceStart", 0);
    editor->setProperty("pendingSlashReplaceEnd", 0);
    slashMenu->setProperty("currentBlockIndex", 0);

    QVariantMap command;
    command.insert(QStringLiteral("type"), QStringLiteral("chat"));
    command.insert(QStringLiteral("label"), QStringLiteral("Chat"));

    const bool fired = QMetaObject::invokeMethod(
        slashMenu,
        "commandSelected",
        Q_ARG(QVariant, command));
    REQUIRE(fired);
    QTest::qWait(80);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("chat"));
    const auto doc = QJsonDocument::fromJson(row.value(QStringLiteral("content")).toString().toUtf8());
    REQUIRE(doc.isObject());
    REQUIRE(doc.object().value(QStringLiteral("prompt")).toString().isEmpty());
    REQUIRE(doc.object().value(QStringLiteral("response")).toString().isEmpty());
}

TEST_CASE("QML: BlockEditor inline slash block commands transform the current block", "[qml][blockeditor][slashmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Ship note /todo\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"b\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Roadmap /heading\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"c\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Ideas /bulleted\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"d\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Steps /numbered\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"e\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"1. Existing /bulleted\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorInlineSlashTransformHost.qml")));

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
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);

    auto runCommand = [&](int blockIndex,
                          int slashStart,
                          int slashEnd,
                          const QString& type,
                          int level = 0) {
        editor->setProperty("pendingSlashInline", true);
        editor->setProperty("pendingSlashBlockIndex", blockIndex);
        editor->setProperty("pendingSlashReplaceStart", slashStart);
        editor->setProperty("pendingSlashReplaceEnd", slashEnd);
        slashMenu->setProperty("currentBlockIndex", blockIndex);

        QVariantMap command;
        command.insert(QStringLiteral("type"), type);
        if (level > 0) {
            command.insert(QStringLiteral("level"), level);
        }

        const bool fired = QMetaObject::invokeMethod(
            slashMenu,
            "commandSelected",
            Q_ARG(QVariant, command));
        REQUIRE(fired);
        QTest::qWait(80);
    };

    QVariantMap row;
    runCommand(0, 10, 15, QStringLiteral("todo"));
    bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("todo"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("Ship note "));
    REQUIRE(row.value(QStringLiteral("checked")).toBool() == false);

    runCommand(1, 8, 16, QStringLiteral("heading"), 2);
    got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 1));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("heading"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("Roadmap "));
    REQUIRE(row.value(QStringLiteral("headingLevel")).toInt() == 2);

    runCommand(2, 6, 15, QStringLiteral("bulleted"));
    got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 2));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("bulleted"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("- Ideas "));

    runCommand(3, 6, 15, QStringLiteral("numbered"));
    got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 3));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("1. Steps "));

    runCommand(4, 12, 21, QStringLiteral("bulleted"));
    got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 4));
    REQUIRE(got);

    REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("bulleted"));
    REQUIRE(row.value(QStringLiteral("content")).toString() == QStringLiteral("- Existing "));
}

TEST_CASE("QML: BlockEditor expands @now after typed space", "[qml][blockeditor][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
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
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Meet @now \",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorAtNowHost.qml")));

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

    QVariant expanded;
    const bool invoked = QMetaObject::invokeMethod(
        editor,
        "expandAtNowShortcut",
        Q_RETURN_ARG(QVariant, expanded),
        Q_ARG(QVariant, 0),
        Q_ARG(QVariant, QStringLiteral("Meet @now ")),
        Q_ARG(QVariant, 10));
    REQUIRE(invoked);
    REQUIRE(expanded.toBool());
    QTest::qWait(80);

    QVariantMap row;
    const bool got = QMetaObject::invokeMethod(
        blockModel,
        "get",
        Q_RETURN_ARG(QVariantMap, row),
        Q_ARG(int, 0));
    REQUIRE(got);

    const auto content = row.value(QStringLiteral("content")).toString();
    const QRegularExpression expected(QStringLiteral("^Meet \\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2} $"));
    REQUIRE(expected.match(content).hasMatch());
}

TEST_CASE("QML: BlockEditor converts leading markdown task markers to todo blocks", "[qml][blockeditor][todo]") {
    registerTypesOnce();

    struct Scenario {
        QString input;
        bool checked;
        QString content;
    };

    const Scenario scenarios[] = {
        { QStringLiteral("- [ ] "), false, QStringLiteral("") },
        { QStringLiteral("[ ] Task"), false, QStringLiteral("Task") },
        { QStringLiteral("- [X] Done"), true, QStringLiteral("Done") },
        { QStringLiteral("[x] Done"), true, QStringLiteral("Done") },
    };

    for (const auto& scenario : scenarios) {
        QQmlEngine engine;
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
            "        editor.blocksModel.append({\n"
            "            blockId: \"a\",\n"
            "            blockType: \"paragraph\",\n"
            "            content: \"\",\n"
            "            depth: 0,\n"
            "            checked: false,\n"
            "            collapsed: false,\n"
            "            language: \"\",\n"
            "            headingLevel: 0\n"
            "        })\n"
            "    }\n"
            "}\n",
            QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorTodoMarkerHost.qml")));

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

        QVariant converted;
        const bool invoked = QMetaObject::invokeMethod(
            editor,
            "convertLeadingTodoMarker",
            Q_RETURN_ARG(QVariant, converted),
            Q_ARG(QVariant, 0),
            Q_ARG(QVariant, scenario.input),
            Q_ARG(QVariant, scenario.input.size()));
        REQUIRE(invoked);
        CAPTURE(scenario.input);
        REQUIRE(converted.toBool());
        QTest::qWait(80);

        QVariantMap row;
        const bool got = QMetaObject::invokeMethod(
            blockModel,
            "get",
            Q_RETURN_ARG(QVariantMap, row),
            Q_ARG(int, 0));
        REQUIRE(got);

        REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("todo"));
        REQUIRE(row.value(QStringLiteral("checked")).toBool() == scenario.checked);
        REQUIRE(row.value(QStringLiteral("content")).toString() == scenario.content);
    }
}

TEST_CASE("QML: BlockEditor Page from Template slash command picks a template", "[qml][blockeditor][slashmenu][template]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
import QtQuick
import QtQuick.Controls
import zinc
ApplicationWindow {
    width: 900
    height: 700
    visible: true
    property var requests: []
    BlockEditor {
        id: editor
        objectName: "blockEditor"
        anchors.fill: parent
        templatePagesProvider: function() {
            return [{ pageId: "tpl-daily", title: "Daily %date" }, { pageId: "tpl-meeting", title: "Meeting" }]
        }
        onCreateChildPageFromTemplateInlineRequested: function(templatePageId, blockIndex, replaceStart, replaceEnd) {
            requests = requests.concat([[templatePageId, blockIndex, replaceStart, replaceEnd].join(",")])
        }
    }
    Component.onCompleted: {
        editor.blocksModel.clear()
        editor.blocksModel.append({ blockId: "a", blockType: "paragraph", content: "/template",
                                    depth: 0, checked: false, collapsed: false, language: "", headingLevel: 0 })
    }
}
)QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashPageTemplateHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    requireWindow(root.get())->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    auto* picker = root->findChild<QObject*>(QStringLiteral("inlineTemplatePicker"));
    REQUIRE(editor);
    REQUIRE(slashMenu);
    REQUIRE(picker);

    slashMenu->setProperty("filterText", QStringLiteral("template"));
    REQUIRE(QMetaObject::invokeMethod(slashMenu, "updateFilteredCommands"));
    const auto filtered = slashMenu->property("filteredCommands").toList();
    REQUIRE_FALSE(filtered.isEmpty());
    const auto command = filtered.first().toMap();
    REQUIRE(command.value(QStringLiteral("label")).toString() == QStringLiteral("Page from Template"));

    editor->setProperty("pendingSlashInline", true);
    editor->setProperty("pendingSlashBlockIndex", 0);
    editor->setProperty("pendingSlashReplaceStart", 0);
    editor->setProperty("pendingSlashReplaceEnd", 9);
    slashMenu->setProperty("currentBlockIndex", 0);
    REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, QVariant(command))));
    QTest::qWait(80);

    REQUIRE(picker->property("visible").toBool());
    REQUIRE_FALSE(picker->property("allowCreate").toBool());
    REQUIRE(picker->property("availablePages").toList().size() == 2);

    // Typing an exact template title selects it rather than creating a page with that name.
    picker->setProperty("queryText", QStringLiteral("Meeting"));
    REQUIRE(QMetaObject::invokeMethod(picker, "updateMatches"));
    REQUIRE(QMetaObject::invokeMethod(picker, "acceptCurrent"));
    QTest::qWait(30);
    const auto requests = root->property("requests").toList();
    REQUIRE(requests.size() == 1);
    CHECK(requests.first().toString() == QStringLiteral("tpl-meeting,0,0,9"));
}

TEST_CASE("QML: Markdown editor hides block-only slash commands", "[qml][slashmenu][template]") {
    QFile file(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto markdownEditor = QString::fromUtf8(file.readAll());
    CHECK(markdownEditor.contains(QStringLiteral("excludedCommandTypes: [\"pageTemplate\"]")));
}

TEST_CASE("QML: BlockEditor creates a titled image file dialog", "[qml][blockeditor][image][i18n]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 700; visible: false
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorImageDialogHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    QVariant dialogVariant;
    REQUIRE(QMetaObject::invokeMethod(editor, "ensureImageFileDialog", Q_RETURN_ARG(QVariant, dialogVariant)));
    auto* dialog = dialogVariant.value<QObject*>();
    REQUIRE(dialog);
    CHECK(dialog->property("title").toString() == QStringLiteral("Select an image"));
    const auto filters = dialog->property("nameFilters").toStringList();
    REQUIRE(filters.size() == 2);
    CHECK(filters.at(0).startsWith(QStringLiteral("Images (*.png")));
    CHECK(filters.at(1) == QStringLiteral("All files (*)"));
}

TEST_CASE("QML: BlockEditor calendar slash commands insert this month, week or year", "[qml][blockeditor][slashmenu][calendar]") {
    registerTypesOnce();

    for (const auto& view : {QStringLiteral("month"), QStringLiteral("week"), QStringLiteral("year")}) {
        DYNAMIC_SECTION("view " << view.toStdString()) {
            QQmlEngine engine;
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
                "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"\", depth: 0,\n"
                "            checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
                "    }\n"
                "}\n",
                QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSlashCalendarHost.qml")));
            if (component.status() == QQmlComponent::Error) {
                FAIL(formatErrors(component.errors()).toStdString());
            }
            std::unique_ptr<QObject> root(component.create());
            REQUIRE(root);
            requireWindow(root.get())->show();
            QTest::qWait(100);

            auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
            auto* blockModel = root->findChild<QObject*>(QStringLiteral("blockModel"));
            auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
            REQUIRE(editor);
            REQUIRE(blockModel);
            REQUIRE(slashMenu);
            editor->setProperty("pendingSlashInline", false);
            editor->setProperty("pendingSlashBlockIndex", 0);
            slashMenu->setProperty("currentBlockIndex", 0);

            const QVariantMap command{{QStringLiteral("type"), QStringLiteral("calendar")},
                                      {QStringLiteral("view"), view},
                                      {QStringLiteral("label"), QStringLiteral("Calendar")}};
            REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, command)));
            QTest::qWait(80);

            QVariantMap row;
            REQUIRE(QMetaObject::invokeMethod(blockModel, "get", Q_RETURN_ARG(QVariantMap, row), Q_ARG(int, 0)));
            REQUIRE(row.value(QStringLiteral("blockType")).toString() == QStringLiteral("calendar"));
            const auto obj = QJsonDocument::fromJson(row.value(QStringLiteral("content")).toString().toUtf8()).object();
            const auto today = QDate::currentDate();
            REQUIRE(obj.value(QStringLiteral("view")).toString() == view);
            REQUIRE(obj.value(QStringLiteral("days")).toObject().isEmpty());
            // New calendars show the journal.
            REQUIRE(obj.value(QStringLiteral("source")).toString() == QStringLiteral("journal"));
            if (view == QStringLiteral("week")) {
                const auto start = QDate::fromString(obj.value(QStringLiteral("start")).toString(), Qt::ISODate);
                REQUIRE(start.dayOfWeek() == 7);
                REQUIRE(start.daysTo(today) >= 0);
                REQUIRE(start.daysTo(today) < 7);
            } else {
                REQUIRE(obj.value(QStringLiteral("year")).toInt() == today.year());
                REQUIRE(obj.contains(QStringLiteral("month")) == (view == QStringLiteral("month")));
            }
        }
    }
}

TEST_CASE("QML: date links open the day's journal page", "[qml][blockeditor][journal]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto* store = qobject_cast<zinc::ui::DataStore*>(engine.singletonInstance<QObject*>("zinc", "DataStore"));
    REQUIRE(store);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    store->setJournalPathPattern(QString());

    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 900\n"
        "    height: 700\n"
        "    visible: true\n"
        "    property string navigated: \"\"\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "        onNavigateToPage: (id) => navigated = id\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Due 2026-10-30\", depth: 0,\n"
        "            checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorDateLinkHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    QTest::qWait(100);
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    QVariant opened;
    REQUIRE(QMetaObject::invokeMethod(editor, "openDatePage", Q_RETURN_ARG(QVariant, opened),
                                      Q_ARG(QVariant, QStringLiteral("2026-10-30T14:00"))));
    REQUIRE(opened.toBool());
    const auto day = store->dailyPageId(QStringLiteral("2026-10-30"));
    REQUIRE_FALSE(day.isEmpty());
    REQUIRE(root->property("navigated").toString() == day);

    QVariant invalid;
    REQUIRE(QMetaObject::invokeMethod(editor, "openDatePage", Q_RETURN_ARG(QVariant, invalid),
                                      Q_ARG(QVariant, QStringLiteral("someday"))));
    REQUIRE_FALSE(invalid.toBool());

    // Text blocks route date links there too.
    root->setProperty("navigated", QString());
    // Block delegates are in the visual tree, not QObject children.
    std::function<QQuickItem*(QQuickItem*)> findParagraph = [&](QQuickItem* item) -> QQuickItem* {
        if (!item) return nullptr;
        if (QString::fromLatin1(item->metaObject()->className()).startsWith(QStringLiteral("ParagraphBlock"))) return item;
        for (auto* child : item->childItems()) {
            if (auto* found = findParagraph(child)) return found;
        }
        return nullptr;
    };
    QObject* paragraph = findParagraph(requireWindow(root.get())->contentItem());
    REQUIRE(paragraph);
    QVariant handled;
    const QVariantMap link{{QStringLiteral("href"), QStringLiteral("zinc://date/2026-10-31")}};
    REQUIRE(QMetaObject::invokeMethod(paragraph, "activateLink", Q_RETURN_ARG(QVariant, handled),
                                      Q_ARG(QVariant, link)));
    REQUIRE(handled.toBool());
    REQUIRE(root->property("navigated").toString() == store->dailyPageId(QStringLiteral("2026-10-31")));
}
