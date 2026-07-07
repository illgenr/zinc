#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QFile>
#include <QMetaObject>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <functional>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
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

QString readFirstExistingText(const QStringList& paths) {
    for (const auto& path : paths) {
        const auto text = readAllText(path);
        if (!text.isEmpty()) return text;
    }
    return {};
}

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 2000, int stepMs = 20) {
    const int iterations = timeoutMs / stepMs;
    for (int i = 0; i < iterations; ++i) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(stepMs);
    }
    return predicate();
}

QObject* requireObjectProperty(QObject* object, const char* propertyName) {
    REQUIRE(object);
    const QVariant value = object->property(propertyName);
    REQUIRE(value.isValid());
    auto* child = qvariant_cast<QObject*>(value);
    REQUIRE(child);
    return child;
}

QObject* blockItemAt(QObject* editor, int index) {
    QVariant result;
    const bool invoked = QMetaObject::invokeMethod(editor,
                                                   "blockItemAt",
                                                   Q_RETURN_ARG(QVariant, result),
                                                   Q_ARG(QVariant, index));
    REQUIRE(invoked);
    return qvariant_cast<QObject*>(result);
}

} // namespace

TEST_CASE("QML: LLM settings page exposes API URL and model fields", "[qml][llm][settings]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 600\n"
        "    height: 400\n"
        "    visible: false\n"
        "    LlmSettingsPage { anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LlmSettingsHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    REQUIRE(root->findChild<QObject*>(QStringLiteral("llmApiUrlField")));
    REQUIRE(root->findChild<QObject*>(QStringLiteral("llmModelField")));
    auto* autoCreateSwitch = root->findChild<QObject*>(QStringLiteral("llmAutoCreateInputSwitch"));
    REQUIRE(autoCreateSwitch);
    REQUIRE(autoCreateSwitch->property("checked").toBool());
}

TEST_CASE("QML: Chat block routes responses below the prompt", "[qml][llm]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ChatBlock.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("property alias textControl: promptText")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"chatStatusText\"")));
    REQUIRE(qml.contains(QStringLiteral("readOnly: true")));
    REQUIRE(qml.contains(QStringLiteral("selectByMouse: true")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("root.save(\"Streaming...\")")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("objectName: \"chatResponseText\"")));
    REQUIRE(qml.contains(QStringLiteral("Keys.onPressed")));
    REQUIRE(qml.contains(QStringLiteral("Qt.ControlModifier")));
    REQUIRE(qml.contains(QStringLiteral("editor.chatOutputBlockId")));
    REQUIRE(qml.contains(QStringLiteral("editor.updateChatOutputBlock")));
    REQUIRE(qml.contains(QStringLiteral("editor.createChatInputBlockAfter")));
    REQUIRE(qml.contains(QStringLiteral("root.flushResponseToBlock()")));
    REQUIRE(qml.contains(QStringLiteral("id: promptRow")));
    REQUIRE(qml.contains(QStringLiteral("promptRow.width - sendButton.implicitWidth")));
    REQUIRE(qml.contains(QStringLiteral("border.width: root.promptChromeVisible ? 1 : 0")));
    REQUIRE(qml.contains(QStringLiteral("visible: root.controlsActive")));
    REQUIRE(qml.contains(QStringLiteral("readonly property bool narrowLayout")));
    REQUIRE(qml.contains(QStringLiteral("readonly property bool promptChromeVisible")));
    REQUIRE(qml.contains(QStringLiteral("color: root.promptChromeVisible ? ThemeManager.surface : \"transparent\"")));
    REQUIRE(qml.contains(QStringLiteral("color: root.promptChromeVisible ? ThemeManager.surfaceHover : \"transparent\"")));
    REQUIRE(qml.contains(QStringLiteral("leftPadding: ThemeManager.spacingSmall")));
    REQUIRE(qml.contains(QStringLiteral("width: root.narrowLayout ? promptRow.width : implicitWidth")));
}

TEST_CASE("QML: Chat prompt border remains visible after focus leaves populated prompt",
          "[qml][llm][focus]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "ApplicationWindow {\n"
        "    width: 640\n"
        "    height: 360\n"
        "    visible: true\n"
        "    ChatBlock {\n"
        "        id: chat\n"
        "        width: parent.width\n"
        "        content: JSON.stringify({ prompt: \"Keep this visible\", responseBlockId: \"\", status: \"\" })\n"
        "    }\n"
        "    TextField {\n"
        "        id: otherField\n"
        "        objectName: \"otherFocusField\"\n"
        "        anchors.top: chat.bottom\n"
        "        text: \"Other\"\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ChatPromptChromeHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* promptInput = root->findChild<QObject*>(QStringLiteral("chatPromptInput"));
    REQUIRE(promptInput);
    auto* otherField = root->findChild<QQuickItem*>(QStringLiteral("otherFocusField"));
    REQUIRE(otherField);

    auto* promptBackground = promptInput->property("background").value<QObject*>();
    REQUIRE(promptBackground);

    otherField->forceActiveFocus();
    QTest::qWait(80);

    REQUIRE_FALSE(promptInput->property("activeFocus").toBool());

    QQmlProperty borderWidth(promptBackground, QStringLiteral("border.width"));
    REQUIRE(borderWidth.isValid());
    REQUIRE(borderWidth.read().toInt() == 1);
}

TEST_CASE("QML: Chat prompt Up and Down can leave the prompt at text boundaries",
          "[qml][llm][arrows]") {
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
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Above\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"b\", blockType: \"chat\", content: JSON.stringify({ prompt: \"Alpha\\nBeta\", responseBlockId: \"\", status: \"\" }), depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"c\", blockType: \"paragraph\", content: \"Below\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ChatPromptArrowNavigationHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(200);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    REQUIRE(waitUntil([&]() {
        return blockItemAt(editor, 1) != nullptr;
    }));

    auto* chatBlock = blockItemAt(editor, 1);
    REQUIRE(chatBlock);
    auto* promptInput = requireObjectProperty(chatBlock, "textControl");

    REQUIRE(QMetaObject::invokeMethod(promptInput, "forceActiveFocus"));
    promptInput->setProperty("cursorPosition", 0);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Up);
    QTest::qWait(120);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);

    REQUIRE(QMetaObject::invokeMethod(promptInput, "forceActiveFocus"));
    const int promptLength = promptInput->property("text").toString().size();
    promptInput->setProperty("cursorPosition", promptLength);
    QTest::qWait(80);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

    QTest::keyClick(window, Qt::Key_Down);
    QTest::qWait(120);
    REQUIRE(editor->property("currentBlockIndex").toInt() == 2);
}

TEST_CASE("QML: LLM preferences default to creating the next input", "[qml][llm]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/llm/LlmPreferences.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("property bool autoCreateInputAfterCompletion: true")));
}

TEST_CASE("QML: BlockEditor exposes chat output block helpers", "[qml][llm]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!qml.isEmpty());

    REQUIRE(qml.contains(QStringLiteral("function chatOutputBlockId")));
    REQUIRE(qml.contains(QStringLiteral("function updateChatOutputBlock")));
    REQUIRE(qml.contains(QStringLiteral("function finishChatOutputBlock")));
    REQUIRE(qml.contains(QStringLiteral("function createChatInputBlockAfter")));
    REQUIRE(qml.contains(QStringLiteral("setPropertyWithoutUndo")));
}

TEST_CASE("Main: network API debug flag is registered", "[qml][llm]") {
    const auto mainCpp = readFirstExistingText({
        QStringLiteral("src/main.cpp"),
        QStringLiteral("../src/main.cpp"),
    });
    REQUIRE(!mainCpp.isEmpty());

    REQUIRE(mainCpp.contains(QStringLiteral("debug-network-api")));
    REQUIRE(mainCpp.contains(QStringLiteral("ZINC_DEBUG_NETWORK_API")));
}
