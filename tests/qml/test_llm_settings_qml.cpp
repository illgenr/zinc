#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QFile>
#include <QStringList>
#include <QUrl>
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
    REQUIRE(qml.contains(QStringLiteral("border.width: promptText.activeFocus ? 1 : 0")));
    REQUIRE(qml.contains(QStringLiteral("visible: root.controlsActive")));
    REQUIRE(qml.contains(QStringLiteral("readonly property bool narrowLayout")));
    REQUIRE(qml.contains(QStringLiteral("color: root.controlsActive ? ThemeManager.surface : \"transparent\"")));
    REQUIRE(qml.contains(QStringLiteral("color: promptText.activeFocus ? ThemeManager.surfaceHover : \"transparent\"")));
    REQUIRE(qml.contains(QStringLiteral("leftPadding: ThemeManager.spacingSmall")));
    REQUIRE(qml.contains(QStringLiteral("width: root.narrowLayout ? promptRow.width : implicitWidth")));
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
