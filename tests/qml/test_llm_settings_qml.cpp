#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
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

QList<QQuickItem*> visualItemsNamed(QQuickItem* item, const QString& name) {
    QList<QQuickItem*> found;
    if (item->objectName() == name && item->isVisible()) found.append(item);
    for (auto* child : item->childItems()) found.append(visualItemsNamed(child, name));
    return found;
}

QVariant evaluate(QObject* root, const QString& expression) {
    QQmlExpression expr(qmlContext(root), root, expression);
    const auto value = expr.evaluate();
    REQUIRE_FALSE(expr.hasError());
    return value;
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

    auto* content = requireWindow(root.get())->contentItem();
    REQUIRE(visualItemsNamed(content, QStringLiteral("llmApiUrlField")).size() == 1);
    REQUIRE(visualItemsNamed(content, QStringLiteral("llmModelField")).size() == 1);
    auto* autoCreateSwitch = root->findChild<QObject*>(QStringLiteral("llmAutoCreateInputSwitch"));
    REQUIRE(autoCreateSwitch);
    REQUIRE(autoCreateSwitch->property("checked").toBool());
}

QObject* createRoutesHost(QQmlEngine& engine, QQmlComponent& component, const char* body) {
    component.setData(QByteArray(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/llm/LlmRoutes.js\" as Routes\n"
        "QtObject {\n") + body + "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LlmRoutesHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    return component.create();
}

TEST_CASE("QML: LlmRoutes migrates the single stored API to one route", "[qml][llm][routes]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    std::unique_ptr<QObject> root(createRoutesHost(engine, component,
        "    property string empty: Routes.serializeRoutes(Routes.parseRoutes(\"\", \"http://mac:1234/v1\", \"lfm\"))\n"
        "    property string broken: Routes.serializeRoutes(Routes.parseRoutes(\"{nope\", \"\", \"\"))\n"
        "    property string stored: Routes.serializeRoutes(Routes.parseRoutes("
        "'[{\"id\":\"a\",\"name\":\"A\",\"apiUrl\":\"u\",\"model\":\"m\"},{\"id\":\"a\"},{\"name\":\"no id\"}]', \"x\", \"y\"))\n"));
    REQUIRE(root);
    CHECK(root->property("empty").toString()
          == QStringLiteral(R"([{"id":"default","name":"","apiUrl":"http://mac:1234/v1","model":"lfm"}])"));
    CHECK(root->property("broken").toString()
          == QStringLiteral(R"([{"id":"default","name":"","apiUrl":"http://localhost:11434/v1","model":"llama3.2"}])"));
    CHECK(root->property("stored").toString()
          == QStringLiteral(R"([{"id":"a","name":"A","apiUrl":"u","model":"m"}])"));
}

TEST_CASE("QML: LlmRoutes keeps an optional max token limit per route", "[qml][llm][routes]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    std::unique_ptr<QObject> root(createRoutesHost(engine, component,
        "    readonly property var one: Routes.parseRoutes(\"\", \"u\", \"m\")\n"
        "    readonly property var limited: Routes.updateRoute(one, \"default\", \"maxTokens\", \" 4096 \")\n"
        "    property string unsetJson: Routes.serializeRoutes(one)\n"
        "    property string limitedJson: Routes.serializeRoutes(limited)\n"
        "    property int reloaded: Routes.routeMaxTokens(Routes.parseRoutes(limitedJson, \"\", \"\")[0])\n"
        "    property int unset: Routes.routeMaxTokens(one[0])\n"
        "    property int junk: Routes.routeMaxTokens(Routes.makeRoute(\"a\", \"\", \"\", \"\", \"lots\"))\n"
        "    property int negative: Routes.routeMaxTokens(Routes.makeRoute(\"a\", \"\", \"\", \"\", \"-3\"))\n"
        "    property int noRoute: Routes.routeMaxTokens(null)\n"));
    REQUIRE(root);
    // An unset limit is not stored, so routes saved before the field existed keep their JSON.
    CHECK(root->property("unsetJson").toString()
          == QStringLiteral(R"([{"id":"default","name":"","apiUrl":"u","model":"m"}])"));
    CHECK(root->property("limitedJson").toString().contains(QStringLiteral(R"("maxTokens":"4096")")));
    CHECK(root->property("reloaded").toInt() == 4096);
    CHECK(root->property("unset").toInt() == 0);
    CHECK(root->property("junk").toInt() == 0);
    CHECK(root->property("negative").toInt() == 0);
    CHECK(root->property("noRoute").toInt() == 0);
}

TEST_CASE("QML: LlmRoutes edits routes without mutating the input", "[qml][llm][routes]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    std::unique_ptr<QObject> root(createRoutesHost(engine, component,
        "    readonly property var one: Routes.parseRoutes(\"\", \"u1\", \"m1\")\n"
        "    readonly property var two: Routes.addRoute(one, \"b\")\n"
        "    readonly property var renamed: Routes.updateRoute(two, \"b\", \"name\", \"Mac\")\n"
        "    property int oneCount: one.length\n"
        "    property int twoCount: two.length\n"
        "    property string twoName: two[1].name\n"
        "    property string renamedName: renamed[1].name\n"
        "    property string ignoredField: JSON.stringify(Routes.updateRoute(one, \"default\", \"id\", \"x\"))\n"
        "    property int afterRemove: Routes.removeRoute(renamed, \"default\").length\n"
        "    property int lastKept: Routes.removeRoute(one, \"default\").length\n"));
    REQUIRE(root);
    CHECK(root->property("oneCount").toInt() == 1);
    CHECK(root->property("twoCount").toInt() == 2);
    CHECK(root->property("twoName").toString().isEmpty());
    CHECK(root->property("renamedName").toString() == QStringLiteral("Mac"));
    CHECK(root->property("ignoredField").toString().contains(QStringLiteral(R"("id":"default")")));
    CHECK(root->property("afterRemove").toInt() == 1);
    CHECK(root->property("lastKept").toInt() == 1);
}

TEST_CASE("QML: LlmRoutes resolves a block's route and falls back to the default", "[qml][llm][routes]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    std::unique_ptr<QObject> root(createRoutesHost(engine, component,
        "    readonly property var routes: [Routes.makeRoute(\"a\", \"\", \"ua\", \"ma\"),"
        " Routes.makeRoute(\"b\", \"Mac\", \"ub\", \"mb\")]\n"
        "    property string own: Routes.resolveRoute(routes, \"a\", \"b\").id\n"
        "    property string missing: Routes.resolveRoute(routes, \"b\", \"gone\").id\n"
        "    property string badDefault: Routes.resolveRoute(routes, \"gone\", \"\").id\n"
        "    property string defaultId: Routes.resolveDefaultId(routes, \"gone\")\n"
        "    property string labelNamed: Routes.routeLabel(routes[1])\n"
        "    property string labelModel: Routes.routeLabel(routes[0])\n"
        "    property bool noRoute: Routes.resolveRoute([], \"a\", \"a\") === null\n"));
    REQUIRE(root);
    CHECK(root->property("own").toString() == QStringLiteral("b"));
    CHECK(root->property("missing").toString() == QStringLiteral("b"));
    CHECK(root->property("badDefault").toString() == QStringLiteral("a"));
    CHECK(root->property("defaultId").toString() == QStringLiteral("a"));
    CHECK(root->property("labelNamed").toString() == QStringLiteral("Mac"));
    CHECK(root->property("labelModel").toString() == QStringLiteral("ma"));
    CHECK(root->property("noRoute").toBool());
}

TEST_CASE("QML: LLM settings fields follow the theme colors", "[qml][llm][settings][theme]") {
    const auto themeMode = GENERATE(0, 1);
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
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LlmSettingsThemeHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    QQmlExpression setMode(qmlContext(root.get()), root.get(),
                           QStringLiteral("ThemeManager.setMode(%1)").arg(themeMode));
    setMode.evaluate();
    REQUIRE_FALSE(setMode.hasError());
    QQmlExpression expected(qmlContext(root.get()), root.get(), QStringLiteral("ThemeManager.background"));
    const auto expectedBackground = expected.evaluate().value<QColor>();

    for (const auto* name : {"llmApiUrlField", "llmModelField"}) {
        INFO(name << " in theme " << themeMode);
        auto* field = visualItemsNamed(requireWindow(root.get())->contentItem(), QString::fromLatin1(name)).value(0);
        REQUIRE(field);
        auto* background = field->property("background").value<QObject*>();
        REQUIRE(background);
        CHECK(background->property("color").value<QColor>() == expectedBackground);
    }
}

TEST_CASE("QML: LLM settings fields stay inside the page and fill its width", "[qml][llm][settings][layout]") {
    const auto pageWidth = GENERATE(360, 900);
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 1000; height: 700; visible: true\n"
        "    LlmSettingsPage { objectName: \"page\"; width: " + QByteArray::number(pageWidth) + "; height: 700 }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LlmSettingsLayoutHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* page = root->findChild<QQuickItem*>(QStringLiteral("page"));
    REQUIRE(page);
    QCoreApplication::processEvents();

    for (const auto* name : {"llmNameField", "llmApiUrlField", "llmModelField"}) {
        const auto fields = visualItemsNamed(window->contentItem(), QString::fromLatin1(name));
        REQUIRE(fields.size() == 1);
        const auto rect = fields.first()->mapRectToItem(page, QRectF(0, 0, fields.first()->width(), fields.first()->height()));
        INFO(name << " at page width " << pageWidth << ": " << rect.left() << ".." << rect.right());
        CHECK(rect.left() >= 0);
        CHECK(rect.right() <= page->width());
        // Label sits above the field, so the field takes most of the page width.
        CHECK(rect.width() >= page->width() * 0.6);
    }
}

TEST_CASE("QML: LLM settings add, default and remove API routes", "[qml][llm][settings][routes]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 700; height: 900; visible: true\n"
        "    LlmSettingsPage { anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LlmSettingsRoutesHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* content = window->contentItem();
    const auto cards = [&] { return visualItemsNamed(content, QStringLiteral("llmRouteCard")); };
    const auto click = [&](QQuickItem* item) {
        REQUIRE(item);
        QTest::mouseClick(window, Qt::LeftButton, {},
                          item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
        QTest::qWait(50);
    };

    REQUIRE(cards().size() == 1);
    CHECK(visualItemsNamed(content, QStringLiteral("llmRemoveRouteButton")).isEmpty());
    CHECK(visualItemsNamed(content, QStringLiteral("llmDefaultBadge")).size() == 1);

    click(visualItemsNamed(content, QStringLiteral("llmAddRouteButton")).value(0));
    REQUIRE(cards().size() == 2);
    CHECK(evaluate(root.get(), QStringLiteral("LlmPreferences.routes.length")).toInt() == 2);
    CHECK(visualItemsNamed(content, QStringLiteral("llmRemoveRouteButton")).size() == 2);

    // Typing in the new card's name field edits that route and keeps focus.
    auto* secondName = visualItemsNamed(content, QStringLiteral("llmNameField")).value(1);
    REQUIRE(secondName);
    REQUIRE(QTest::qWaitFor([&] { return secondName->hasActiveFocus(); }));
    for (const char key : {'M', 'a', 'c'}) QTest::keyClick(window, key);
    CHECK(evaluate(root.get(), QStringLiteral("LlmPreferences.routes[1].name")).toString() == QStringLiteral("Mac"));
    CHECK(secondName->hasActiveFocus());

    const auto secondId = evaluate(root.get(), QStringLiteral("LlmPreferences.routes[1].id")).toString();
    click(visualItemsNamed(content, QStringLiteral("llmMakeDefaultButton")).value(0));
    CHECK(evaluate(root.get(), QStringLiteral("LlmPreferences.defaultRouteId")).toString() == secondId);

    // Removing the default route moves the default to the one left.
    click(visualItemsNamed(content, QStringLiteral("llmRemoveRouteButton")).value(1));
    REQUIRE(cards().size() == 1);
    CHECK(evaluate(root.get(), QStringLiteral("LlmPreferences.defaultRouteId")).toString()
          == evaluate(root.get(), QStringLiteral("LlmPreferences.routes[0].id")).toString());
}

TEST_CASE("QML: Chat block offers an API picker when more than one route is saved", "[qml][llm][routes]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "ApplicationWindow {\n"
        "    width: 640; height: 360; visible: true\n"
        "    property string lastContent: \"\"\n"
        "    ChatBlock {\n"
        "        objectName: \"chat\"\n"
        "        width: parent.width\n"
        "        content: JSON.stringify({ prompt: \"Hi\", responseBlockId: \"\", status: \"\", routeId: \"b\" })\n"
        "        onContentEdited: function(c) { lastContent = c }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ChatRouteHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* chat = root->findChild<QObject*>(QStringLiteral("chat"));
    REQUIRE(chat);
    const auto selector = visualItemsNamed(window->contentItem(), QStringLiteral("chatRouteSelector"));
    // One saved route: no picker.
    CHECK(selector.isEmpty());
    auto* picker = root->findChild<QQuickItem*>(QStringLiteral("chatRouteSelector"));
    REQUIRE(picker);
    CHECK_FALSE(picker->isVisible());

    evaluate(root.get(), QStringLiteral(
        "LlmPreferences.routes = [{ id: \"a\", name: \"Local\", apiUrl: \"ua\", model: \"ma\" },"
        " { id: \"b\", name: \"\", apiUrl: \"ub\", model: \"mb\" }]"));
    evaluate(root.get(), QStringLiteral("LlmPreferences.setDefaultRoute(\"a\")"));
    QCoreApplication::processEvents();

    // The prompt has text, so the chrome and the picker show the block's own route.
    CHECK(picker->isVisible());
    CHECK(picker->property("currentText").toString() == QStringLiteral("mb"));
    CHECK(evaluate(chat, QStringLiteral("activeRoute.apiUrl")).toString() == QStringLiteral("ub"));

    REQUIRE(QMetaObject::invokeMethod(chat, "selectRoute", Q_ARG(QVariant, 0)));
    CHECK(picker->property("currentText").toString() == QStringLiteral("Local"));
    CHECK(evaluate(chat, QStringLiteral("activeRoute.model")).toString() == QStringLiteral("ma"));
    CHECK(root->property("lastContent").toString().contains(QStringLiteral(R"("routeId":"a")")));

    // A block whose route was removed falls back to the default.
    evaluate(root.get(), QStringLiteral("LlmPreferences.setDefaultRoute(\"b\")"));
    evaluate(root.get(), QStringLiteral("LlmPreferences.removeRoute(\"a\")"));
    QCoreApplication::processEvents();
    CHECK(evaluate(chat, QStringLiteral("activeRoute.id")).toString() == QStringLiteral("b"));
    CHECK_FALSE(picker->isVisible());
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
    REQUIRE(qml.contains(QStringLiteral("flushResponseToBlock()")));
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

TEST_CASE("QML: ChatReasoning splits inline think tags from the answer", "[qml][llm][reasoning]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(QByteArray(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/llm/ChatReasoning.js\" as R\n"
        "QtObject {\n"
        "    function both(raw) { const s = R.splitThinking(raw); return s.reasoning + '|' + s.answer }\n"
        "    property string plain: both('Just an answer')\n"
        "    property string tagged: both('<think>\\nhmm\\n</think>\\n\\nAnswer')\n"
        "    property string open: both('<think>still going')\n"
        "    property string partialOpen: both('<thi')\n"
        "    property string partialClose: both('<think>a</thi')\n"
        // The chat template opened <think>, so the reply starts mid-reasoning.
        "    property string prefilled: both('reasoning here</think>Answer')\n"
        "    property string later: both('Use <think> tags like this')\n"
        "    property string mode: R.traceMode('expanded') + ',' + R.traceMode('discard') + ',' + R.traceMode('junk')\n"
        "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ChatReasoningHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    CHECK(root->property("plain").toString() == QStringLiteral("|Just an answer"));
    CHECK(root->property("tagged").toString() == QStringLiteral("hmm|Answer"));
    CHECK(root->property("open").toString() == QStringLiteral("still going|"));
    CHECK(root->property("partialOpen").toString() == QStringLiteral("|"));
    CHECK(root->property("partialClose").toString() == QStringLiteral("a|"));
    CHECK(root->property("prefilled").toString() == QStringLiteral("reasoning here|Answer"));
    CHECK(root->property("later").toString() == QStringLiteral("|Use <think> tags like this"));
    CHECK(root->property("mode").toString() == QStringLiteral("expanded,discard,collapsed"));
}

namespace {

struct ChatHarness {
    QQmlEngine engine;
    QQmlComponent component{&engine};
    std::unique_ptr<QObject> root;
    QObject* editor = nullptr;
    QObject* chat = nullptr;

    explicit ChatHarness(const char* traceMode) {
        registerTypesOnce();
        component.setData(QByteArray(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import zinc\n"
            "ApplicationWindow {\n"
            "    width: 800; height: 600; visible: true\n"
            "    BlockEditor { id: editor; objectName: \"blockEditor\"; anchors.fill: parent }\n"
            "    Component.onCompleted: {\n"
            "        LlmPreferences.thinkingTrace = \"") + traceMode + "\"\n"
            "        editor.blocksModel.clear()\n"
            "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Above\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
            "        editor.blocksModel.append({ blockId: \"chat\", blockType: \"chat\", content: JSON.stringify({ prompt: \"Why?\", responseBlockId: \"\", status: \"\" }), depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
            "    }\n"
            "}\n",
            QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ChatReasoningEditorHost.qml")));
        if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
        root.reset(component.create());
        REQUIRE(root);
        requireWindow(root.get())->show();
        editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
        REQUIRE(editor);
        REQUIRE(waitUntil([&]() {
            auto* block = blockItemAt(editor, 1);
            return block && qvariant_cast<QObject*>(block->property("blockControl")) != nullptr;
        }));
        chat = requireObjectProperty(blockItemAt(editor, 1), "blockControl");
        REQUIRE(QMetaObject::invokeMethod(chat, "prepareResponseBlocks"));
    }

    void reasoning(const QString& text) { REQUIRE(QMetaObject::invokeMethod(chat, "receiveReasoning", Q_ARG(QVariant, text))); }
    void answer(const QString& text) { REQUIRE(QMetaObject::invokeMethod(chat, "receiveAnswer", Q_ARG(QVariant, text))); }
    void finish(const QString& reason) { REQUIRE(QMetaObject::invokeMethod(chat, "completeRequest", Q_ARG(QVariant, reason))); }

    QStringList shape() const {
        QStringList out;
        const auto count = evaluate(editor, QStringLiteral("blocksModel.count")).toInt();
        for (int i = 0; i < count; ++i) {
            const auto row = evaluate(editor, QStringLiteral("blocksModel.get(%1)").arg(i)).toMap();
            auto entry = row.value("blockType").toString() + ":" + row.value("content").toString();
            if (row.value("blockType").toString() == QStringLiteral("toggle"))
                entry += row.value("collapsed").toBool() ? QStringLiteral(" [collapsed]") : QStringLiteral(" [open]");
            if (row.value("blockType").toString() != QStringLiteral("chat")) out << entry;
        }
        return out;
    }
};

} // namespace

TEST_CASE("QML: Chat reasoning goes into a collapsed Thinking toggle above the answer", "[qml][llm][reasoning]") {
    ChatHarness h("collapsed");
    h.reasoning(QStringLiteral("Let me"));
    h.reasoning(QStringLiteral(" think."));
    CHECK(h.shape() == QStringList{QStringLiteral("paragraph:Above"),
                                   QStringLiteral("toggle:Thinking…\nLet me think. [collapsed]"),
                                   QStringLiteral("paragraph:")});
    h.answer(QStringLiteral("Because."));
    h.finish(QStringLiteral("stop"));
    CHECK(h.shape() == QStringList{QStringLiteral("paragraph:Above"),
                                   QStringLiteral("toggle:Thinking\nLet me think. [collapsed]"),
                                   QStringLiteral("paragraph:Because.")});
    CHECK(h.chat->property("status").toString().isEmpty());

    // A second reply without reasoning removes the old trace.
    REQUIRE(QMetaObject::invokeMethod(h.chat, "prepareResponseBlocks"));
    h.answer(QStringLiteral("Again."));
    h.finish(QStringLiteral("stop"));
    CHECK(h.shape() == QStringList{QStringLiteral("paragraph:Above"), QStringLiteral("paragraph:Again.")});
}

TEST_CASE("QML: Chat reasoning in inline think tags is split out, expanded when asked", "[qml][llm][reasoning]") {
    ChatHarness h("expanded");
    h.answer(QStringLiteral("<think>hmm</thi"));
    h.answer(QStringLiteral("nk>Answer"));
    h.finish(QStringLiteral("stop"));
    CHECK(h.shape() == QStringList{QStringLiteral("paragraph:Above"),
                                   QStringLiteral("toggle:Thinking\nhmm [open]"),
                                   QStringLiteral("paragraph:Answer")});
}

TEST_CASE("QML: Chat reasoning is removed when traces are not saved", "[qml][llm][reasoning]") {
    ChatHarness h("discard");
    h.reasoning(QStringLiteral("private"));
    CHECK(h.shape().size() == 3);
    h.answer(QStringLiteral("Done."));
    h.finish(QStringLiteral("stop"));
    CHECK(h.shape() == QStringList{QStringLiteral("paragraph:Above"), QStringLiteral("paragraph:Done.")});
}

TEST_CASE("QML: Chat reply cut off by the token limit says so", "[qml][llm][reasoning]") {
    ChatHarness h("collapsed");
    h.reasoning(QStringLiteral("Or something like"));
    h.finish(QStringLiteral("length"));
    CHECK(h.chat->property("status").toString() == QStringLiteral("Stopped at the token limit."));
    CHECK(h.shape().contains(QStringLiteral("toggle:Thinking\nOr something like [collapsed]")));
}
