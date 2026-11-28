// Declarative extension UI (plan/desktop-extensions.md, "Declarative UI"): manifest contribution
// points in the registry, panel and status state, the dialog round trip in the controller, and
// the QML components that draw them (toolbar, status bar, panel, dialog, context menu entries).
// The reference package is tests/extensions/fixtures/packages/ui-demo.

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include <memory>

#include "ui/ExtensionCommandController.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::ExtensionCommandController;
using zinc::ui::ExtensionRegistry;

#if defined(ZINC_EXTENSION_HOST_PATH)

namespace {

QString fixture(const QString& relative) {
    return QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/") + relative;
}

void installFixture(const QString& package, const QString& root, const QString& folder) {
    const QDir dir(root);
    REQUIRE(dir.mkpath(folder));
    for (const QString& name : {QStringLiteral("manifest.json"), QStringLiteral("main.scm")}) {
        REQUIRE(QFile::copy(fixture("packages/" + package + "/" + name), dir.filePath(folder + "/" + name)));
    }
}

void writePackage(const QString& root, const QString& folder, const QString& manifest, const QString& scheme) {
    const QDir dir(root);
    REQUIRE(dir.mkpath(folder));
    for (const auto& [name, text] : {std::pair{QStringLiteral("manifest.json"), manifest},
                                     std::pair{QStringLiteral("main.scm"), scheme}}) {
        QFile file(dir.filePath(folder + "/" + name));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
    }
}

struct HelperEnv {
    explicit HelperEnv(const QByteArray& path)
        : had(qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST")), previous(qgetenv("ZINC_EXTENSION_HOST")) {
        qputenv("ZINC_EXTENSION_HOST", path);
    }
    ~HelperEnv() {
        if (had) qputenv("ZINC_EXTENSION_HOST", previous);
        else qunsetenv("ZINC_EXTENSION_HOST");
    }
    bool had;
    QByteArray previous;
};

QVariant evalIn(QObject* scope, const QString& expression) {
    QQmlExpression expr(QQmlEngine::contextForObject(scope), scope, expression);
    const QVariant value = expr.evaluate();
    INFO(expression.toStdString() << " -> " << expr.error().toString().toStdString());
    REQUIRE_FALSE(expr.hasError());
    return value;
}

QVariantMap targetFor(const QString& text, bool editable = true) {
    return {{"pageId", "p1"}, {"anchorId", ""}, {"text", text}, {"start", 0},
            {"end", static_cast<int>(text.size())}, {"editable", editable}, {"generation", 1}};
}

QObject* createWindow(QQmlEngine& engine, ExtensionRegistry& registry, const QString& body) {
    zinc::ui::registerQmlTypes();
    engine.rootContext()->setContextProperty("testRegistry", &registry);
    QQmlComponent component(&engine);
    component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nimport zinc\n"
                       "ApplicationWindow { width: 900; height: 700; visible: true\n" + body + "\n}")
                          .toUtf8(),
                      QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ExtensionUiHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        QStringList lines;
        for (const auto& e : component.errors()) lines.append(e.toString());
        FAIL(lines.join('\n').toStdString());
    }
    QObject* host = component.create();
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host);
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(100);
    return host;
}

// Delegates made by Repeaters and Loaders are not always QObject children of the component, so
// search the visual tree (including popups' content) by object name.
void collectItems(QQuickItem* item, const QString& name, QList<QObject*>& out) {
    if (!item) return;
    if (item->objectName() == name) out.append(item);
    for (QQuickItem* child : item->childItems()) collectItems(child, name, out);
}

QList<QObject*> findItems(QObject* root, const QString& name) {
    QList<QObject*> out;
    if (auto* item = qobject_cast<QQuickItem*>(root)) {
        collectItems(item, name, out);
    }
    if (auto* window = qobject_cast<QQuickWindow*>(root)) {
        collectItems(window->contentItem(), name, out);
    }
    return out;
}

QObject* findItem(QObject* root, const QString& name) {
    const auto all = findItems(root, name);
    return all.isEmpty() ? nullptr : all.front();
}

QObject* contentOf(QObject* popup) {
    return popup->property("contentItem").value<QQuickItem*>();
}

QVariantMap statusItem(const ExtensionRegistry& r, const QString& id) {
    for (const QVariant& v : r.statusItems()) {
        if (v.toMap().value("itemId") == id) return v.toMap();
    }
    return {};
}

const QString kUiDemo = QStringLiteral("org.example.ui-demo");

// Runs a command on a controller and waits for it to finish.
void runAndWait(ExtensionCommandController& c, const QString& pkg, const QString& cmd, const QVariantMap& target) {
    REQUIRE(c.run(pkg, cmd, target));
    REQUIRE(QTest::qWaitFor([&] { return !c.busy(); }, 15000));
}

}  // namespace

// ---- Registry: contribution points -------------------------------------------------------------

TEST_CASE("registry lists contributions of enabled valid packages only", "[extension-ui][registry]") {
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    installFixture("word-count", root.path(), "word-count");
    // Invalid contributions: the package is listed with issues and contributes nothing.
    writePackage(root.path(), "broken",
                 R"({"id":"org.example.broken","version":"1.0.0","apiVersion":1,"name":"Broken","entry":"main.scm",
                     "contributes":{"toolbar":[{"command":"x","icon":"icons/x.png"}]},
                     "commands":[{"id":"x","title":"X","capabilities":["ui.toolbar"]}]})",
                 "(define-command \"x\" (lambda () (message \"x\")))");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    const QVariantList toolbar = registry.toolbarItems();
    REQUIRE(toolbar.size() == 1);
    const QVariantMap button = toolbar.front().toMap();
    CHECK(button.value("packageId") == kUiDemo);
    CHECK(button.value("commandId") == "stats");
    CHECK(button.value("title") == "Selection statistics");
    CHECK(button.value("icon") == "▦");  // the fixed icon name "table", drawn by Zinc
    CHECK(button.value("tooltip") == "Show selection statistics");

    const QVariantList menu = registry.contextMenuItems();
    REQUIRE(menu.size() == 1);
    CHECK(menu.front().toMap().value("commandId") == "shout");
    CHECK(menu.front().toMap().value("when") == "selection");

    REQUIRE(registry.statusItems().size() == 1);
    CHECK(statusItem(registry, "words").value("text") == "Words: -");
    CHECK(statusItem(registry, "words").value("commandId") == "stats");

    REQUIRE(registry.panels().size() == 1);
    CHECK(registry.panels().front().toMap().value("panelId") == "stats");
    CHECK(registry.panels().front().toMap().value("title") == "Statistics");

    // The broken package is listed, invalid, with the issue; it contributes nothing.
    bool sawBroken = false;
    for (const QVariant& e : registry.extensions()) {
        if (e.toMap().value("folderName") == "broken") {
            sawBroken = true;
            CHECK_FALSE(e.toMap().value("valid").toBool());
            CHECK(e.toMap().value("issues").toList().front().toMap().value("code") == "invalid-icon");
        }
    }
    CHECK(sawBroken);

    // The command spec carries what the host checks UI results against.
    const auto spec = registry.commandSpec(kUiDemo, "stats");
    REQUIRE(spec.has_value());
    CHECK(spec->panelIds == QStringList{"stats"});
    CHECK(spec->statusIds == QStringList{"words"});
    CHECK(spec->commandIds == QStringList{"stats", "shout", "reset"});

    QSignalSpy changed(&registry, &ExtensionRegistry::extensionsChanged);
    REQUIRE(registry.setExtensionEnabled(kUiDemo, false));
    CHECK(changed.size() >= 1);
    CHECK(registry.toolbarItems().isEmpty());
    CHECK(registry.contextMenuItems().isEmpty());
    CHECK(registry.statusItems().isEmpty());
    CHECK(registry.panels().isEmpty());
}

// ---- Controller: panels, status and the dialog round trip --------------------------------------

TEST_CASE("a command fills its panel and status item, and disabling clears them", "[extension-ui][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);
    QSignalSpy statusChanged(&registry, &ExtensionRegistry::statusItemsChanged);

    REQUIRE(registry.openPanel(kUiDemo, "stats"));
    CHECK(registry.activePanel().value("title") == "Statistics");
    CHECK(registry.activePanelContent().isEmpty());  // nothing runs when a panel opens

    runAndWait(controller, kUiDemo, "stats", targetFor("one two three"));
    CHECK(notices.isEmpty());
    CHECK(statusItem(registry, "words").value("text") == "Words: 3");
    CHECK(statusChanged.size() >= 1);
    const QVariantList content = registry.activePanelContent();
    REQUIRE(content.size() == 3);
    CHECK(content[0].toMap().value("type") == "heading");
    CHECK(content[1].toMap().value("type") == "table");
    CHECK(content[1].toMap().value("rows").toList().size() == 3);
    CHECK(content[2].toMap().value("type") == "button");
    CHECK(registry.panelContent(kUiDemo, "stats").size() == 3);

    // The panel's reset button runs another command of the same package.
    runAndWait(controller, kUiDemo, "reset", targetFor(""));
    CHECK(statusItem(registry, "words").value("text") == "Words: -");
    CHECK(registry.activePanelContent().size() == 1);

    runAndWait(controller, kUiDemo, "stats", targetFor("a b"));
    REQUIRE(registry.setExtensionEnabled(kUiDemo, false));
    CHECK(registry.activePanel().isEmpty());          // the open panel closed
    CHECK(registry.activePanelContent().isEmpty());
    CHECK(registry.panelContent(kUiDemo, "stats").isEmpty());
    CHECK(registry.statusItems().isEmpty());
    // Enabled again: the session state is gone, the manifest's text is back.
    REQUIRE(registry.setExtensionEnabled(kUiDemo, true));
    CHECK(statusItem(registry, "words").value("text") == "Words: -");
    CHECK(registry.panelContent(kUiDemo, "stats").isEmpty());
}

TEST_CASE("only the owning package updates its panel and status items", "[extension-ui][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    writePackage(root.path(), "intruder",
                 R"({"id":"org.example.intruder","version":"1.0.0","apiVersion":1,"name":"Intruder","entry":"main.scm",
                     "contributes":{"panels":[{"id":"mine","title":"Mine"}],"statusBar":[{"id":"mine","text":"-"}]},
                     "commands":[{"id":"poke","title":"Poke","capabilities":["ui.panel","ui.statusBar"]},
                                 {"id":"nocap","title":"No cap","capabilities":[]},
                                 {"id":"button","title":"Button","capabilities":["ui.panel"]}]})",
                 "(define-command \"poke\" (lambda () (effects (set-status 'mine \"ok\") (update-panel 'stats (ui-text \"x\")))))\n"
                 "(define-command \"nocap\" (lambda () (set-status 'mine \"x\")))\n"
                 "(define-command \"button\" (lambda () (update-panel 'mine (ui-button \"Go\" 'elsewhere))))\n");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);

    // 'stats belongs to ui-demo, not to this package: the whole result is refused, zero effects.
    runAndWait(controller, "org.example.intruder", "poke", targetFor(""));
    REQUIRE(notices.size() == 1);
    CHECK(notices.takeFirst().front().toMap().value("kind") == "error");
    CHECK(statusItem(registry, "mine").value("text") == "-");
    CHECK(registry.panelContent(kUiDemo, "stats").isEmpty());
    CHECK(registry.panelContent("org.example.intruder", "stats").isEmpty());

    // A command without the capability cannot even build the result.
    runAndWait(controller, "org.example.intruder", "nocap", targetFor(""));
    REQUIRE(notices.size() == 1);
    CHECK(notices.takeFirst().front().toMap().value("kind") == "error");
    CHECK(statusItem(registry, "mine").value("text") == "-");

    // A panel button may only run a command of its own package.
    runAndWait(controller, "org.example.intruder", "button", targetFor(""));
    REQUIRE(notices.size() == 1);
    CHECK(notices.takeFirst().front().toMap().value("kind") == "error");
    CHECK(registry.panelContent("org.example.intruder", "mine").isEmpty());

    // The registry itself refuses undeclared targets.
    CHECK_FALSE(registry.applyUiResult("org.example.intruder",
                                       QJsonObject{{"kind", "setStatus"}, {"item", "words"}, {"text", "x"}}));
    CHECK_FALSE(registry.openPanel("org.example.intruder", "stats"));
}

TEST_CASE("a dialog reruns the command with the answer and keeps the original target",
          "[extension-ui][controller][dialog]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy dialogs(&controller, &ExtensionCommandController::dialogRequested);
    QSignalSpy replaces(&controller, &ExtensionCommandController::replaceReady);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);

    runAndWait(controller, kUiDemo, "shout", targetFor("hello"));
    REQUIRE(dialogs.size() == 1);
    CHECK(controller.dialogOpen());
    const QVariantMap dialog = dialogs.front().front().toMap();
    CHECK(dialog.value("title") == "Shout");
    CHECK(dialog.value("elements").toList().size() == 3);
    CHECK(dialog.value("buttons").toList().front().toMap().value("id") == "go");
    CHECK(replaces.isEmpty());  // nothing is replaced before the user answers

    REQUIRE(controller.submitDialog("go", {{"suffix", "?"}, {"upper", true}}));
    CHECK_FALSE(controller.dialogOpen());
    REQUIRE(QTest::qWaitFor([&] { return !replaces.isEmpty(); }, 15000));
    CHECK(replaces.front().at(1).toString() == "HELLO?");
    CHECK(replaces.front().at(0).toMap().value("text") == "hello");  // the ORIGINAL captured target
    CHECK(replaces.front().at(0).toMap().value("pageId") == "p1");
    CHECK(notices.isEmpty());
}

TEST_CASE("cancelling or mis-answering a dialog runs nothing", "[extension-ui][controller][dialog]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy replaces(&controller, &ExtensionCommandController::replaceReady);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);

    runAndWait(controller, kUiDemo, "shout", targetFor("hello"));
    REQUIRE(controller.dialogOpen());
    controller.cancelDialog();
    CHECK_FALSE(controller.dialogOpen());
    CHECK_FALSE(controller.submitDialog("go", {}));  // nothing open

    runAndWait(controller, kUiDemo, "shout", targetFor("hello"));
    CHECK_FALSE(controller.submitDialog("nope", {}));  // a button the dialog did not show
    CHECK_FALSE(controller.dialogOpen());
    REQUIRE(notices.size() == 1);
    CHECK(notices.takeFirst().front().toMap().value("kind") == "error");

    runAndWait(controller, kUiDemo, "shout", targetFor("hello"));
    CHECK_FALSE(controller.submitDialog("go", {{"upper", "maybe"}}));  // wrong type for a check box
    QTest::qWait(200);
    CHECK(replaces.isEmpty());
    CHECK_FALSE(controller.busy());

    // Disabling the package while its dialog is open drops the dialog.
    runAndWait(controller, kUiDemo, "shout", targetFor("hello"));
    REQUIRE(controller.dialogOpen());
    registry.setExtensionEnabled(kUiDemo, false);
    CHECK_FALSE(controller.dialogOpen());
}

// ---- QML components -----------------------------------------------------------------------------

TEST_CASE("QML: the toolbar shows contributed buttons, runs them, and follows enablement",
          "[extension-ui][toolbar]") {
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry,
        "ExtensionToolbar { id: tb; objectName: 'tb'; registry: testRegistry; width: parent.width }"));
    auto* toolbar = host->findChild<QObject*>("tb");
    REQUIRE(toolbar);
    CHECK_FALSE(toolbar->property("visible").toBool());  // nothing contributed

    installFixture("ui-demo", root.path(), "ui-demo");
    registry.reload();
    QTest::qWait(50);
    CHECK(toolbar->property("visible").toBool());
    const auto buttons = findItems(toolbar, "extensionToolbarButton");
    REQUIRE(buttons.size() == 1);
    CHECK(buttons.front()->property("text").toString() == "▦");
    CHECK(buttons.front()->property("commandId").toString() == "stats");

    QSignalSpy requested(toolbar, SIGNAL(commandRequested(QString, QString)));
    QMetaObject::invokeMethod(buttons.front(), "clicked");
    REQUIRE(requested.size() == 1);
    CHECK(requested.front().at(0).toString() == kUiDemo);
    CHECK(requested.front().at(1).toString() == "stats");

    registry.setExtensionEnabled(kUiDemo, false);
    QTest::qWait(50);
    CHECK_FALSE(toolbar->property("visible").toBool());
    CHECK(findItems(toolbar, "extensionToolbarButton").isEmpty());
}

TEST_CASE("QML: a toolbar click runs the command on the editor and updates status and panel",
          "[extension-ui][toolbar][status][panel]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry,
        "ColumnLayout { anchors.fill: parent\n"
        "  ExtensionToolbar { id: tb; objectName: 'tb'; registry: testRegistry; Layout.fillWidth: true\n"
        "    onCommandRequested: function(p, c) { ed.runExtensionCommand(p, c, ed.captureExtensionTarget()) } }\n"
        "  MarkdownEditor { id: ed; objectName: 'ed'; Layout.fillWidth: true; Layout.fillHeight: true\n"
        "    extensionRegistry: testRegistry }\n"
        "  ExtensionStatusBar { id: sb; objectName: 'sb'; registry: testRegistry; Layout.fillWidth: true }\n"
        "  ExtensionPanel { id: pn; objectName: 'pn'; registry: testRegistry; Layout.fillWidth: true\n"
        "    Layout.preferredHeight: 200\n"
        "    onCommandRequested: function(p, c) { ed.runExtensionCommand(p, c, ed.captureExtensionTarget()) } }\n"
        "}"));
    auto* editor = host->findChild<QObject*>("ed");
    auto* area = host->findChild<QObject*>("markdownEditorTextArea");
    auto* toolbar = host->findChild<QObject*>("tb");
    auto* statusBar = host->findChild<QObject*>("sb");
    auto* panel = host->findChild<QObject*>("pn");
    REQUIRE((editor && area && toolbar && statusBar && panel));
    editor->setProperty("pageId", "page-ui");
    editor->setProperty("loadingContent", true);
    area->setProperty("text", "alpha beta gamma delta");
    editor->setProperty("loadingContent", false);
    QTest::qWait(150);
    editor->setProperty("dirty", false);
    QMetaObject::invokeMethod(area, "select", Q_ARG(int, 0), Q_ARG(int, 22));

    // Status bar: manifest text first; a click on the item runs its command too.
    auto items = findItems(statusBar, "extensionStatusItem");
    REQUIRE(items.size() == 1);
    CHECK(items.front()->property("itemText").toString() == "Words: -");
    CHECK_FALSE(panel->property("visible").toBool());  // closed until opened

    REQUIRE(registry.openPanel(kUiDemo, "stats"));
    QTest::qWait(50);
    CHECK(panel->property("visible").toBool());
    CHECK(findItem(panel, "extensionPanelEmpty")->property("visible").toBool());

    auto* button = findItems(toolbar, "extensionToolbarButton").front();
    QMetaObject::invokeMethod(button, "clicked");
    REQUIRE(QTest::qWaitFor([&] {
        const auto now = findItems(statusBar, "extensionStatusItem");
        return !now.isEmpty() && now.front()->property("itemText").toString() == "Words: 4";
    }, 15000));
    // The panel draws the table the command returned, as plain text.
    QTest::qWait(100);
    const auto cells = findItems(panel, "extensionPanelTableCell");
    QStringList texts;
    for (QObject* cell : cells) texts.append(cell->property("text").toString());
    CHECK(texts == QStringList{"Words", "4", "Lines", "1", "Characters", "22"});
    CHECK(findItem(panel, "extensionPanelHeading")->property("text").toString() == "Selection");
    CHECK(findItem(panel, "extensionPanelTitle")->property("text").toString().contains("Statistics"));

    // The panel's button runs another command of the package: reset.
    auto* resetButton = findItem(panel, "extensionPanelButton");
    REQUIRE(resetButton);
    CHECK(resetButton->property("text").toString() == "Reset");
    QMetaObject::invokeMethod(resetButton, "clicked");
    REQUIRE(QTest::qWaitFor([&] {
        const auto now = findItems(statusBar, "extensionStatusItem");
        return !now.isEmpty() && now.front()->property("itemText").toString() == "Words: -";
    }, 15000));
    CHECK(area->property("text").toString() == "alpha beta gamma delta");  // UI commands never edit the page

    // Disabling the package removes everything it contributed.
    registry.setExtensionEnabled(kUiDemo, false);
    QTest::qWait(50);
    CHECK_FALSE(toolbar->property("visible").toBool());
    CHECK_FALSE(statusBar->property("visible").toBool());
    CHECK_FALSE(panel->property("visible").toBool());
}

TEST_CASE("QML: the panel draws list, code and text elements without interpreting them",
          "[extension-ui][panel]") {
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry, "ExtensionPanel { id: pn; objectName: 'pn'; registry: testRegistry; anchors.fill: parent }"));
    auto* panel = host->findChild<QObject*>("pn");
    REQUIRE(panel);
    REQUIRE(registry.openPanel(kUiDemo, "stats"));
    const QJsonObject update = QJsonDocument::fromJson(R"j({"kind":"updatePanel","panel":"stats","content":[
        {"type":"text","text":"<b>not bold</b> https://example.com [link](x)"},
        {"type":"list","items":["one","<i>two</i>"]},
        {"type":"code","text":"(+ 1 2)\n  <u>x</u>"}]})j").object();
    REQUIRE(registry.applyUiResult(kUiDemo, update));
    QTest::qWait(100);
    auto* text = findItem(panel, "extensionPanelText");
    REQUIRE(text);
    CHECK(text->property("text").toString() == "<b>not bold</b> https://example.com [link](x)");
    CHECK(text->property("textFormat").toInt() == 0 + Qt::PlainText);
    auto* code = findItem(panel, "extensionPanelCode");
    REQUIRE(code);
    CHECK(findItem(panel, "extensionPanelList") != nullptr);

    QSignalSpy closed(panel, SIGNAL(closeRequested()));
    QMetaObject::invokeMethod(findItem(panel, "extensionPanelCloseButton"), "clicked");
    CHECK(closed.size() == 1);
}

TEST_CASE("QML: context menu entries appear for a selection and always-entries without one",
          "[extension-ui][context-menu]") {
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    writePackage(root.path(), "always",
                 R"({"id":"org.example.always","version":"1.0.0","apiVersion":1,"name":"Always","entry":"main.scm",
                     "contributes":{"contextMenu":[{"command":"hi","when":"always"}]},
                     "commands":[{"id":"hi","title":"Say hi","capabilities":["ui.contextMenu"]}]})",
                 "(define-command \"hi\" (lambda () (message \"hi\")))");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry,
        "Menu { id: m; objectName: 'm'\n"
        "  MenuItem { text: 'Copy' }\n"
        "  MenuSeparator { id: marker }\n"
        "  MenuItem { text: 'Select all' }\n"
        "  ExtensionContextItems { id: ci; objectName: 'ci'; menu: m; marker: marker; registry: testRegistry }\n"
        "}"));
    auto* menu = host->findChild<QObject*>("m");
    auto* items = host->findChild<QObject*>("ci");
    REQUIRE((menu && items));
    const auto rows = [&] {
        return evalIn(menu, "JSON.stringify((function() { const r = []; for (let i = 0; i < count; i++) { "
                            "const e = itemAt(i); if (e && e.text !== undefined) r.push(e.text) } return r })())")
            .toString().toStdString();
    };
    CHECK(rows() == R"j(["Copy","Say hi","Select all"])j");  // no selection: only the always entry

    items->setProperty("hasSelection", true);
    QTest::qWait(50);
    CHECK(rows() == R"j(["Copy","Say hi","Shout selection","Select all"])j");  // placed before the separator

    QSignalSpy triggered(items, SIGNAL(commandTriggered(QString, QString)));
    const auto entries = menu->findChildren<QObject*>("extensionContextItem");
    REQUIRE(entries.size() == 2);
    QMetaObject::invokeMethod(entries.back(), "triggered");
    REQUIRE(triggered.size() == 1);
    CHECK(triggered.front().at(0).toString() == kUiDemo);
    CHECK(triggered.front().at(1).toString() == "shout");

    registry.setExtensionEnabled(kUiDemo, false);
    QTest::qWait(50);
    CHECK(rows() == R"j(["Copy","Say hi","Select all"])j");
    registry.setExtensionEnabled("org.example.always", false);
    QTest::qWait(50);
    CHECK(rows() == R"j(["Copy","Select all"])j");
}

TEST_CASE("QML: the Extensions menu lists panels and opens them", "[extension-ui][menu]") {
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry, "Menu { id: m; ExtensionsMenu { id: ext; objectName: 'ext'; registry: testRegistry } }"));
    auto* menu = host->findChild<QObject*>("ext");
    REQUIRE(menu);
    const auto panelItems = menu->findChildren<QObject*>("extensionsPanelItem");
    REQUIRE(panelItems.size() == 1);
    CHECK(panelItems.front()->property("text").toString().contains("Statistics"));
    QSignalSpy requested(menu, SIGNAL(panelRequested(QString, QString)));
    QMetaObject::invokeMethod(panelItems.front(), "triggered");
    REQUIRE(requested.size() == 1);
    CHECK(requested.front().at(0).toString() == kUiDemo);
    CHECK(requested.front().at(1).toString() == "stats");
    // The last entry is still Manage Extensions.
    CHECK(evalIn(menu, "itemAt(count - 1).text").toString() == "Manage Extensions…");
    registry.openPanel(kUiDemo, "stats");
    CHECK(panelItems.front()->property("checked").toBool());
    registry.setExtensionEnabled(kUiDemo, false);
    QTest::qWait(50);
    CHECK(menu->findChildren<QObject*>("extensionsPanelItem").isEmpty());
}

TEST_CASE("QML: a dialog is drawn by Zinc, submitted into the editor and applied as one edit",
          "[extension-ui][dialog]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry, "MarkdownEditor { objectName: 'ed'; anchors.fill: parent; extensionRegistry: testRegistry }"));
    auto* editor = host->findChild<QObject*>("ed");
    auto* area = host->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE((editor && area));
    editor->setProperty("pageId", "page-dialog");
    editor->setProperty("loadingContent", true);
    area->setProperty("text", "say hello now");
    editor->setProperty("loadingContent", false);
    editor->setProperty("dirty", false);
    QMetaObject::invokeMethod(area, "select", Q_ARG(int, 4), Q_ARG(int, 9));
    const QVariantMap target = evalIn(editor, "captureExtensionTarget()").toMap();
    CHECK(target.value("text") == "hello");

    QVariant ok;
    REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, ok),
                                      Q_ARG(QVariant, kUiDemo), Q_ARG(QVariant, "shout"), Q_ARG(QVariant, target)));
    auto* dialog = host->findChild<QObject*>("extensionDialog");
    REQUIRE(dialog);
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }, 15000));
    CHECK(findItem(contentOf(host->findChild<QObject*>("extensionDialog")), "extensionDialogTitle")->property("text").toString() == "Shout");
    CHECK(findItem(contentOf(host->findChild<QObject*>("extensionDialog")), "extensionDialogText")->property("text").toString()
          == "Add a suffix to the selected text.");
    auto* input = findItem(contentOf(host->findChild<QObject*>("extensionDialog")), "extensionDialogInput");
    REQUIRE(input);
    CHECK(input->property("text").toString() == "!");  // the declared default
    CHECK(findItem(contentOf(host->findChild<QObject*>("extensionDialog")), "extensionDialogCheckbox")->property("checked").toBool());
    // Nothing changed yet.
    CHECK(area->property("text").toString() == "say hello now");

    // The text moves on while the dialog is open: the answer is applied to the captured target only if
    // it is still there. Here it is, so type a suffix and submit.
    QMetaObject::invokeMethod(dialog, "setValue", Q_ARG(QVariant, "suffix"), Q_ARG(QVariant, "?!"));
    const auto buttons = findItems(contentOf(dialog), "extensionDialogButton");
    REQUIRE(buttons.size() == 1);
    CHECK(buttons.front()->property("text").toString() == "Shout");
    QMetaObject::invokeMethod(buttons.front(), "clicked");
    REQUIRE(QTest::qWaitFor([&] { return area->property("text").toString() != "say hello now"; }, 15000));
    CHECK(area->property("text").toString() == "say HELLO?! now");
    CHECK(editor->property("dirty").toBool());
    QMetaObject::invokeMethod(area, "undo");
    CHECK(area->property("text").toString() == "say hello now");

    // Cancel does nothing.
    REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, ok),
                                      Q_ARG(QVariant, kUiDemo), Q_ARG(QVariant, "shout"), Q_ARG(QVariant, target)));
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }, 15000));
    QMetaObject::invokeMethod(findItem(contentOf(host->findChild<QObject*>("extensionDialog")), "extensionDialogCancelButton"), "clicked");
    QTest::qWait(300);
    CHECK(area->property("text").toString() == "say hello now");
    CHECK_FALSE(dialog->property("opened").toBool());
}

TEST_CASE("QML: a stale target after the dialog drops the replacement", "[extension-ui][dialog]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("ui-demo", root.path(), "ui-demo");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry, "MarkdownEditor { objectName: 'ed'; anchors.fill: parent; extensionRegistry: testRegistry }"));
    auto* editor = host->findChild<QObject*>("ed");
    auto* area = host->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE((editor && area));
    editor->setProperty("pageId", "page-stale");
    editor->setProperty("loadingContent", true);
    area->setProperty("text", "keep hello");
    editor->setProperty("loadingContent", false);
    QMetaObject::invokeMethod(area, "select", Q_ARG(int, 5), Q_ARG(int, 10));
    const QVariantMap target = evalIn(editor, "captureExtensionTarget()").toMap();
    QVariant ok;
    REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, ok),
                                      Q_ARG(QVariant, kUiDemo), Q_ARG(QVariant, "shout"), Q_ARG(QVariant, target)));
    auto* dialog = host->findChild<QObject*>("extensionDialog");
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }, 15000));
    // The user edits the selected word before pressing the dialog's button.
    area->setProperty("text", "keep HELLO2");
    QMetaObject::invokeMethod(findItems(contentOf(dialog), "extensionDialogButton").front(), "clicked");
    auto* notice = host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "stale"; }, 15000));
    CHECK(area->property("text").toString() == "keep HELLO2");
}

#endif
