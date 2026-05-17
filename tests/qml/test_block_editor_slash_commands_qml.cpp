#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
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
