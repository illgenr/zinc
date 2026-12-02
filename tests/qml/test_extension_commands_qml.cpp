// Running installed extension commands from menus (plan/desktop-extensions.md, phases 2 and 3):
// registry command listing, ExtensionCommandController, the Extensions submenu, and applying
// results in the Markdown editor and the block editor.

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include <memory>

#include "ui/DataStore.hpp"
#include "ui/ExtensionCommandController.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/ScriptApi.hpp"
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
        REQUIRE(QFile::copy(fixture("packages/" + package + "/" + name),
                            dir.filePath(folder + "/" + name)));
    }
}

void writePackage(const QString& root, const QString& folder, const QString& manifest,
                  const QString& scheme) {
    const QDir dir(root);
    REQUIRE(dir.mkpath(folder));
    for (const auto& [name, text] : {std::pair{QStringLiteral("manifest.json"), manifest},
                                     std::pair{QStringLiteral("main.scm"), scheme}}) {
        QFile file(dir.filePath(folder + "/" + name));
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
    }
}

// A command that never returns, to keep a run pending.
void installSpinner(const QString& root) {
    writePackage(root, "spin",
                 R"({"id":"org.example.spin","version":"1.0.0","apiVersion":1,"name":"Spinner",
                     "entry":"main.scm",
                     "commands":[{"id":"spin","title":"Spin forever","capabilities":["selection.read"]}]})",
                 "(define-command \"spin\" (lambda () (let loop () (loop))))");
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

std::string menuRows(QObject* menu) {
    return evalIn(menu,
                  "JSON.stringify((function() { const rows = []; "
                  "for (let i = 0; i < count; i++) { const e = itemAt(i); "
                  "if (e && e.text !== undefined && (e.objectName === 'extensionsEmptyItem' ? e.listed : true) && e.objectName !== 'extensionsManageItem') "
                  "rows.push(e.text + (e.enabled ? '' : ' (off)')) } return rows })())")
        .toString()
        .toStdString();
}

QObject* createWindow(QQmlEngine& engine, ExtensionRegistry& registry, const QString& body) {
    zinc::ui::registerQmlTypes();
    engine.rootContext()->setContextProperty("testRegistry", &registry);
    QQmlComponent component(&engine);
    component.setData(("import QtQuick\nimport QtQuick.Controls\nimport zinc\n"
                       "ApplicationWindow { width: 900; height: 700; visible: true\n" + body + "\n}")
                          .toUtf8(),
                      QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ExtensionCommandsHost.qml")));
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

}  // namespace

// ---- Registry -------------------------------------------------------------------------------

TEST_CASE("ExtensionRegistry lists runnable commands of enabled packages only", "[extension-commands]") {
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    installFixture("word-count", root.path(), "word-count");
    REQUIRE(QDir(root.path()).mkpath("broken"));
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    QVariantList groups = registry.commandGroups();
    REQUIRE(groups.size() == 2);  // the broken folder has no commands to list
    CHECK(groups[0].toMap().value("packageName") == "Line tools");
    const QVariantMap sort = groups[0].toMap().value("commands").toList().front().toMap();
    CHECK(sort.value("commandId") == "sort");
    CHECK(sort.value("title") == "Sort selected lines");
    CHECK(sort.value("packageId") == "org.example.sort-lines");
    CHECK(groups[1].toMap().value("packageName") == "Word count");

    const auto spec = registry.commandSpec("org.example.sort-lines", "sort");
    REQUIRE(spec.has_value());
    CHECK(spec->entry == "main.scm");
    CHECK(spec->capabilities == QStringList{"selection.read", "selection.replace"});
    CHECK_FALSE(registry.commandSpec("org.example.sort-lines", "nope").has_value());

    QSignalSpy changed(&registry, &ExtensionRegistry::extensionsChanged);
    REQUIRE(registry.setExtensionEnabled("org.example.sort-lines", false));
    CHECK(changed.size() >= 1);
    groups = registry.commandGroups();
    REQUIRE(groups.size() == 1);
    CHECK(groups[0].toMap().value("packageName") == "Word count");
    CHECK_FALSE(registry.commandSpec("org.example.sort-lines", "sort").has_value());
}

// ---- Controller -----------------------------------------------------------------------------

TEST_CASE("ExtensionCommandController shows a message result", "[extension-commands][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("word-count", root.path(), "word-count");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    REQUIRE(controller.available());

    QSignalSpy notices(&controller, &ExtensionCommandController::notice);
    QSignalSpy replaces(&controller, &ExtensionCommandController::replaceReady);
    REQUIRE(controller.run("org.example.word-count", "count", targetFor("two words")));
    CHECK(controller.busy());
    CHECK(controller.busyTitle() == "Count selected words");
    REQUIRE(QTest::qWaitFor([&] { return !controller.busy(); }, 15000));
    REQUIRE(notices.size() == 1);
    const QVariantMap notice = notices.front().front().toMap();
    CHECK(notice.value("kind") == "message");
    CHECK(notice.value("text") == "2 words");
    CHECK(replaces.isEmpty());
}

TEST_CASE("ExtensionCommandController hands a replacement to the editor", "[extension-commands][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);

    QSignalSpy replaces(&controller, &ExtensionCommandController::replaceReady);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);
    REQUIRE(controller.run("org.example.sort-lines", "sort", targetFor("pear\napple")));
    REQUIRE(QTest::qWaitFor([&] { return !replaces.isEmpty(); }, 15000));
    CHECK(replaces.front().at(1).toString() == "apple\npear");
    CHECK(replaces.front().at(0).toMap().value("text") == "pear\napple");
    CHECK(replaces.front().at(2).toMap().value("commandId") == "sort");
    CHECK(notices.isEmpty());
    CHECK_FALSE(controller.busy());
}

TEST_CASE("ExtensionCommandController applies nothing to a read-only target", "[extension-commands][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy replaces(&controller, &ExtensionCommandController::replaceReady);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);
    REQUIRE(controller.run("org.example.sort-lines", "sort", targetFor("b\na", false)));
    REQUIRE(QTest::qWaitFor([&] { return !notices.isEmpty(); }, 15000));
    CHECK(replaces.isEmpty());
    CHECK(notices.front().front().toMap().value("kind") == "error");
}

TEST_CASE("ExtensionCommandController reports errors as plain text and runs one command at a time",
          "[extension-commands][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installSpinner(root.path());
    installFixture("word-count", root.path(), "word-count");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);

    CHECK_FALSE(controller.run("org.example.unknown", "x", targetFor("")));
    REQUIRE(notices.size() == 1);
    CHECK(notices.takeFirst().front().toMap().value("kind") == "error");

    REQUIRE(controller.run("org.example.spin", "spin", targetFor("")));
    CHECK_FALSE(controller.run("org.example.word-count", "count", targetFor("a b")));  // busy
    REQUIRE(notices.size() == 1);
    CHECK(notices.takeFirst().front().toMap().value("kind") == "info");

    // Stop (cancelAll) drops the run silently and frees the controller.
    controller.cancelAll();
    CHECK_FALSE(controller.busy());
    QTest::qWait(300);
    CHECK(notices.isEmpty());
    REQUIRE(controller.run("org.example.word-count", "count", targetFor("a b")));
    REQUIRE(QTest::qWaitFor([&] { return !notices.isEmpty(); }, 15000));
    CHECK(notices.front().front().toMap().value("text") == "2 words");
}

TEST_CASE("Disabling a package cancels its pending run and drops the result",
          "[extension-commands][controller]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installSpinner(root.path());
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);
    QSignalSpy replaces(&controller, &ExtensionCommandController::replaceReady);

    REQUIRE(controller.run("org.example.spin", "spin", targetFor("")));
    REQUIRE(controller.busy());
    REQUIRE(registry.setExtensionEnabled("org.example.spin", false));
    CHECK_FALSE(controller.busy());
    QTest::qWait(400);
    CHECK(notices.isEmpty());
    CHECK(replaces.isEmpty());
    CHECK_FALSE(controller.run("org.example.spin", "spin", targetFor("")));  // disabled now
}

TEST_CASE("ExtensionCommandController times out a stuck command with a plain-text error",
          "[extension-commands][controller][timeout]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installSpinner(root.path());
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ExtensionCommandController controller;
    controller.setRegistry(&registry);
    QSignalSpy notices(&controller, &ExtensionCommandController::notice);
    REQUIRE(controller.run("org.example.spin", "spin", targetFor("")));
    REQUIRE(QTest::qWaitFor([&] { return !notices.isEmpty(); }, 30000));
    const QVariantMap notice = notices.front().front().toMap();
    CHECK(notice.value("kind") == "error");
    CHECK(notice.value("text").toString().contains("Spin forever"));
    CHECK_FALSE(controller.busy());
}

TEST_CASE("ExtensionCommandController verifies targets with the pure staleness rules",
          "[extension-commands][controller]") {
    ExtensionCommandController controller;
    const QVariantMap captured = targetFor("abc");
    QVariantMap live{{"pageId", "p1"}, {"anchorId", ""}, {"textAtRange", "abc"},
                     {"selectionStart", 0}, {"editable", true}, {"generation", 1}};
    CHECK(controller.verifyTarget(captured, live).isEmpty());
    live["textAtRange"] = "abd";
    CHECK(controller.verifyTarget(captured, live) == "selection-changed");
    live["textAtRange"] = "abc";
    live["pageId"] = "p2";
    CHECK(controller.verifyTarget(captured, live) == "page-changed");
}

// ---- Menu -----------------------------------------------------------------------------------

TEST_CASE("QML: the Extensions menu lists enabled commands by package and follows enablement",
          "[extension-commands][menu]") {
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    QQmlEngine engine;
    std::unique_ptr<QObject> host(createWindow(
        engine, registry,
        "Menu { id: menu; objectName: 'host'\n"
        "  ExtensionsMenu { id: ext; objectName: 'ext'; registry: testRegistry }\n"
        "}"));
    auto* menu = host->findChild<QObject*>("ext");
    REQUIRE(menu);

    // Empty folder: a disabled placeholder and the manage entry.
    CHECK(menuRows(menu) == R"j(["No extension commands (off)"])j");
    CHECK(evalIn(menu, "itemAt(count - 1).text").toString() == "Manage Extensions…");

    installFixture("word-count", root.path(), "word-count");
    installFixture("sort-lines", root.path(), "sort-lines");
    registry.reload();
    QTest::qWait(50);
    CHECK(menuRows(menu)
          == R"j(["Line tools (off)","Sort selected lines","Word count (off)","Count selected words"])j");

    QSignalSpy triggered(menu, SIGNAL(commandTriggered(QString, QString)));
    evalIn(menu, "itemAt(1).triggered()");
    REQUIRE(triggered.size() == 1);
    CHECK(triggered.front().at(0).toString() == "org.example.sort-lines");
    CHECK(triggered.front().at(1).toString() == "sort");

    registry.setExtensionEnabled("org.example.sort-lines", false);
    QTest::qWait(50);
    CHECK(menuRows(menu) == R"j(["Word count (off)","Count selected words"])j");

    QSignalSpy manage(menu, SIGNAL(manageRequested()));
    evalIn(menu, "itemAt(count - 1).triggered()");
    CHECK(manage.size() == 1);

    registry.setExtensionEnabled("org.example.word-count", false);
    QTest::qWait(50);
    CHECK(menuRows(menu) == R"j(["No extension commands (off)"])j");
}

// ---- Markdown editor ------------------------------------------------------------------------

namespace {

struct MarkdownFixture {
    QQmlEngine engine;
    std::unique_ptr<QObject> host;
    QObject* editor = nullptr;
    QObject* area = nullptr;
    QObject* controller = nullptr;

    MarkdownFixture(ExtensionRegistry& registry, const QString& text, bool readOnly = false) {
        host.reset(createWindow(
            engine, registry,
            QStringLiteral("MarkdownEditor { objectName: 'ed'; anchors.fill: parent;\n"
                           "  extensionRegistry: testRegistry; readOnly: %1 }")
                .arg(readOnly ? "true" : "false")));
        editor = host->findChild<QObject*>("ed");
        REQUIRE(editor);
        area = host->findChild<QObject*>("markdownEditorTextArea");
        REQUIRE(area);
        controller = editor->property("extensionCommands").value<QObject*>();
        REQUIRE(controller);
        editor->setProperty("pageId", "page-md");
        editor->setProperty("loadingContent", true);
        area->setProperty("text", text);
        editor->setProperty("loadingContent", false);
        editor->setProperty("dirty", false);
    }
    void select(int start, int end) {
        REQUIRE(QMetaObject::invokeMethod(area, "select", Q_ARG(int, start), Q_ARG(int, end)));
    }
    QString text() const { return area->property("text").toString(); }
    QVariantMap target() const { return evalIn(editor, "captureExtensionTarget()").toMap(); }
    bool run(const QString& pkg, const QString& cmd, const QVariantMap& t) {
        QVariant ok;
        REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, ok),
                                          Q_ARG(QVariant, pkg), Q_ARG(QVariant, cmd),
                                          Q_ARG(QVariant, t)));
        return ok.toBool();
    }
};

}  // namespace

TEST_CASE("QML: Markdown editor applies a replaceSelection as one undoable edit",
          "[extension-commands][markdown]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    MarkdownFixture f(registry, "zebra\npear\napple\nkeep");

    f.select(0, 16);  // the first three lines
    const QVariantMap target = f.target();
    CHECK(target.value("text") == "zebra\npear\napple");
    CHECK(target.value("editable").toBool());
    QMetaObject::invokeMethod(f.area, "deselect");  // the menu took focus; the capture stands

    REQUIRE(f.run("org.example.sort-lines", "sort", target));
    REQUIRE(QTest::qWaitFor([&] { return f.text() != "zebra\npear\napple\nkeep"; }, 15000));
    CHECK(f.text() == "apple\npear\nzebra\nkeep");
    CHECK(f.editor->property("dirty").toBool());  // normal change path, so it will be saved

    // One undo restores the original text.
    QMetaObject::invokeMethod(f.area, "undo");
    CHECK(f.text() == "zebra\npear\napple\nkeep");
    QMetaObject::invokeMethod(f.area, "redo");
    CHECK(f.text() == "apple\npear\nzebra\nkeep");
}

TEST_CASE("QML: Markdown editor shows a message result as plain text", "[extension-commands][markdown]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("word-count", root.path(), "word-count");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    MarkdownFixture f(registry, "one two three");
    f.select(0, 13);
    REQUIRE(f.run("org.example.word-count", "count", f.target()));
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(notice);
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "message"; }, 15000));
    CHECK(notice->property("message").toString() == "3 words");
    CHECK(notice->property("opened").toBool());
    auto* text = notice->findChild<QObject*>("extensionCommandNoticeText");
    REQUIRE(text);
    CHECK(text->property("text").toString() == "3 words");
    CHECK(f.text() == "one two three");
}

TEST_CASE("QML: Markdown editor drops a stale replacement and offers a rerun",
          "[extension-commands][markdown]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    MarkdownFixture f(registry, "pear\napple");
    f.select(0, 10);
    REQUIRE(f.run("org.example.sort-lines", "sort", f.target()));
    // The user types into the selected text before the helper answers.
    f.area->setProperty("text", "pears\napple");
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "stale"; }, 15000));
    CHECK(f.text() == "pears\napple");  // not applied
    CHECK(notice->property("packageId").toString() == "org.example.sort-lines");
    CHECK(notice->property("commandId").toString() == "sort");

    // Rerun on the new selection works.
    f.select(0, 11);
    QMetaObject::invokeMethod(notice, "rerunRequested", Q_ARG(QString, "org.example.sort-lines"),
                              Q_ARG(QString, "sort"));
    REQUIRE(QTest::qWaitFor([&] { return f.text() == "apple\npears"; }, 15000));
}

TEST_CASE("QML: Markdown editor never replaces text on a read-only page",
          "[extension-commands][markdown]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    MarkdownFixture f(registry, "pear\napple", true);
    f.select(0, 10);
    const QVariantMap target = f.target();
    CHECK_FALSE(target.value("editable").toBool());
    REQUIRE(f.run("org.example.sort-lines", "sort", target));
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "error"; }, 15000));
    CHECK(f.text() == "pear\napple");
}

TEST_CASE("QML: changing the Markdown editor's page cancels a pending command",
          "[extension-commands][markdown]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installSpinner(root.path());
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    MarkdownFixture f(registry, "x");
    REQUIRE(f.run("org.example.spin", "spin", f.target()));
    CHECK(f.controller->property("busy").toBool());
    f.editor->setProperty("pageId", "other-page");
    CHECK_FALSE(f.controller->property("busy").toBool());
}

// ---- Block editor ---------------------------------------------------------------------------

namespace {

struct BlockFixture {
    QQmlEngine engine;
    std::unique_ptr<QObject> host;
    QObject* editor = nullptr;
    QObject* controller = nullptr;

    explicit BlockFixture(ExtensionRegistry& registry, bool readOnly = false) {
        host.reset(createWindow(
            engine, registry,
            QStringLiteral("BlockEditor { objectName: 'ed'; anchors.fill: parent;\n"
                           "  extensionRegistry: testRegistry; readOnly: %1 }")
                .arg(readOnly ? "true" : "false")));
        editor = host->findChild<QObject*>("ed");
        REQUIRE(editor);
        controller = editor->property("extensionCommands").value<QObject*>();
        REQUIRE(controller);
        evalIn(editor, "pageId = 'page-blocks'");
        evalIn(editor, "blocksModel.clear()");
        evalIn(editor, "blocksModel.append({blockId: 'b1', blockType: 'paragraph', content: 'zebra\\npear\\napple'})");
        evalIn(editor, "blocksModel.append({blockId: 'b2', blockType: 'paragraph', content: 'other'})");
        QTest::qWait(100);
        editor->setProperty("dirty", false);
    }
    QObject* textControl(int index) const {
        return evalIn(editor, QStringLiteral("ensureBlockTextControl(blockItemAt(%1))").arg(index))
            .value<QObject*>();
    }
    QString content(int index) const {
        return evalIn(editor, QStringLiteral("blocksModel.get(%1).content").arg(index)).toString();
    }
    QVariantMap target(int index) const {
        evalIn(editor, QStringLiteral("currentBlockIndex = %1").arg(index));
        return evalIn(editor, QStringLiteral("captureExtensionTarget(%1)").arg(index)).toMap();
    }
    bool run(const QString& pkg, const QString& cmd, const QVariantMap& t) {
        QVariant ok;
        REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, ok),
                                          Q_ARG(QVariant, pkg), Q_ARG(QVariant, cmd),
                                          Q_ARG(QVariant, t)));
        return ok.toBool();
    }
};

}  // namespace

TEST_CASE("QML: block editor applies a replaceSelection to the focused block, undoably",
          "[extension-commands][block]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    BlockFixture f(registry);
    QObject* tc = f.textControl(0);
    REQUIRE(tc);
    QMetaObject::invokeMethod(tc, "select", Q_ARG(int, 0), Q_ARG(int, 16));
    const QVariantMap target = f.target(0);
    CHECK(target.value("text") == "zebra\npear\napple");
    CHECK(target.value("anchorId") == "b1");
    CHECK(target.value("editable").toBool());

    REQUIRE(f.run("org.example.sort-lines", "sort", target));
    REQUIRE(QTest::qWaitFor([&] { return f.content(0) != "zebra\npear\napple"; }, 15000));
    CHECK(f.content(0) == "apple\npear\nzebra");
    CHECK(f.content(1) == "other");
    CHECK(f.editor->property("dirty").toBool());  // scheduled for the normal autosave

    evalIn(f.editor, "performUndo()");
    CHECK(f.content(0) == "zebra\npear\napple");
}

TEST_CASE("QML: block editor shows a message and drops a stale result",
          "[extension-commands][block]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    installFixture("word-count", root.path(), "word-count");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    BlockFixture f(registry);
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(notice);
    QObject* tc = f.textControl(0);
    REQUIRE(tc);
    QMetaObject::invokeMethod(tc, "select", Q_ARG(int, 0), Q_ARG(int, 16));

    REQUIRE(f.run("org.example.word-count", "count", f.target(0)));
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "message"; }, 15000));
    CHECK(notice->property("message").toString() == "3 words");

    // Stale: the block's content changes while the command runs.
    REQUIRE(f.run("org.example.sort-lines", "sort", f.target(0)));
    evalIn(f.editor, "replaceBlockContentRange(0, 0, 5, 'ZEBRA')");
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "stale"; }, 15000));
    CHECK(f.content(0) == "ZEBRA\npear\napple");
}

TEST_CASE("QML: block editor does not replace in a read-only page", "[extension-commands][block]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    BlockFixture f(registry, true);
    QObject* tc = f.textControl(0);
    REQUIRE(tc);
    QMetaObject::invokeMethod(tc, "select", Q_ARG(int, 0), Q_ARG(int, 16));
    const QVariantMap target = f.target(0);
    CHECK_FALSE(target.value("editable").toBool());
    REQUIRE(f.run("org.example.sort-lines", "sort", target));
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(QTest::qWaitFor([&] { return notice->property("kind").toString() == "error"; }, 15000));
    CHECK(f.content(0) == "zebra\npear\napple");
}

TEST_CASE("QML: editor context menus carry an Extensions submenu", "[extension-commands][menu]") {
    QTemporaryDir root;
    installFixture("word-count", root.path(), "word-count");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    {
        MarkdownFixture f(registry, "text");
        auto* menu = f.host->findChild<QObject*>("markdownExtensionsMenu");
        REQUIRE(menu);
        CHECK(menuRows(menu) == R"j(["Word count (off)","Count selected words"])j");
    }
    {
        BlockFixture f(registry);
        auto* menu = f.host->findChild<QObject*>("blockExtensionsMenu");
        REQUIRE(menu);
        CHECK(menuRows(menu) == R"j(["Word count (off)","Count selected words"])j");
        registry.setExtensionEnabled("org.example.word-count", false);
        QTest::qWait(50);
        CHECK(menuRows(menu) == R"j(["No extension commands (off)"])j");
    }
}

namespace {

struct EnvOverride {
    EnvOverride(const char* name, const QByteArray& value)
        : name_(name), had_(qEnvironmentVariableIsSet(name)), previous_(qgetenv(name)) {
        qputenv(name, value);
    }
    ~EnvOverride() {
        if (had_) qputenv(name_, previous_);
        else qunsetenv(name_);
    }
    const char* name_;
    bool had_;
    QByteArray previous_;
};

struct ApiBlockFixture {
    QQmlEngine engine;
    std::unique_ptr<QObject> host;
    QObject* editor = nullptr;
    QObject* controller = nullptr;
    zinc::ui::DataStore* store = nullptr;
    std::unique_ptr<zinc::ui::DataStoreServices> services;

    explicit ApiBlockFixture(ExtensionRegistry& registry) {
        host.reset(createWindow(
            engine, registry,
            QStringLiteral("BlockEditor { objectName: 'ed'; cursorTabId: 'tab1'; anchors.fill: parent;\n"
                           "  extensionRegistry: testRegistry }")));
        editor = host->findChild<QObject*>("ed");
        REQUIRE(editor);
        controller = editor->property("extensionCommands").value<QObject*>();
        REQUIRE(controller);
        store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
        REQUIRE(store);
        REQUIRE(store->resetDatabase());
        QVariantList updates{QVariantMap{
            {QStringLiteral("pageId"), QStringLiteral("p1")},
            {QStringLiteral("title"), QStringLiteral("API Page")},
            {QStringLiteral("parentId"), QString()},
            {QStringLiteral("depth"), 0},
            {QStringLiteral("sortOrder"), 0},
            {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:00")},
            {QStringLiteral("contentMarkdown"), QStringLiteral("first block\n\nsecond block")},
        }};
        QMetaObject::invokeMethod(store, "applyPageUpdates", Q_ARG(QVariantList, updates));
        services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
        zinc::ui::DataStoreServices* svc = services.get();
        zinc::ui::ScriptApi::setContextProvider([svc] { return svc->context(false); });
        QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("p1")));
        REQUIRE(QTest::qWaitFor([&] { return blockCount() == 2; }, 5000));
    }

    ~ApiBlockFixture() { zinc::ui::ScriptApi::setContextProvider({}); }

    QObject* model() const { return editor->property("blocksModel").value<QObject*>(); }
    int blockCount() const { return model()->property("count").toInt(); }
    QString content(int row) const {
        QVariantMap map;
        QMetaObject::invokeMethod(model(), "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
        return map.value(QStringLiteral("content")).toString();
    }
    QString blockType(int row) const {
        QVariantMap map;
        QMetaObject::invokeMethod(model(), "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
        return map.value(QStringLiteral("blockType")).toString();
    }
    int undoIndex() const {
        int out = -1;
        QMetaObject::invokeMethod(model(), "undoIndex", Q_RETURN_ARG(int, out));
        return out;
    }
    QVariantMap target(int index) const {
        evalIn(editor, QStringLiteral("currentBlockIndex = %1").arg(index));
        return evalIn(editor, QStringLiteral("captureExtensionTarget(%1)").arg(index)).toMap();
    }
    bool run(const QString& pkg, const QString& cmd, const QVariantMap& t) {
        QVariant ok;
        REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, ok),
                                          Q_ARG(QVariant, pkg), Q_ARG(QVariant, cmd),
                                          Q_ARG(QVariant, t)));
        return ok.toBool();
    }
};

}  // namespace

TEST_CASE("QML: Biwa extension command uses Application API with manifest capabilities and undo/redo",
          "[extension-commands][script-api][biwa]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir root;
    writePackage(
        root.path(), "api-insert",
        R"({"id":"org.example.api-insert","version":"1.0.0","apiVersion":1,"name":"API Insert",
            "entry":"main.scm",
            "commands":[
              {"id":"insert-note","title":"Insert Note",
               "capabilities":["workspace.read","document.read","document.write","context.read"]},
              {"id":"read-only","title":"Read Only",
               "capabilities":["workspace.read"]}
            ]})",
        "(define-command \"insert-note\" (lambda ()\n"
        "  (let* ((ctx (zinc-context))\n"
        "         (pid (cdr (assoc \"pageId\" ctx)))\n"
        "         (page (zinc-call \"pages.get\" (list (cons \"pageId\" pid))))\n"
        "         (title (cdr (assoc \"title\" (cdr (assoc \"page\" page)))))\n"
        "         (ins (zinc-call \"blocks.insert\"\n"
        "                (list (cons \"position\" \"after\")\n"
        "                      (cons \"target\" (list (cons \"kind\" \"origin\")))\n"
        "                      (cons \"blocks\" (vector (list (cons \"type\" \"paragraph\")\n"
        "                                                   (cons \"text\" (string-append \"inserted on \" title)))))))))\n"
        "    (message (string-append pid \":\" (cdr (assoc \"durability\" ins)))))))\n"
        "(define-command \"read-only\" (lambda ()\n"
        "  (let* ((tree (zinc-call \"tree.get\" '()))\n"
        "         (ins-err (with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
        "                    (lambda () (zinc-call \"blocks.insert\"\n"
        "                      (list (cons \"position\" \"after\")\n"
        "                            (cons \"target\" (list (cons \"kind\" \"origin\")))\n"
        "                            (cons \"blocks\" (vector (list (cons \"type\" \"paragraph\") (cons \"text\" \"x\")))))))))\n"
        "         (create-err (with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
        "                       (lambda () (zinc-call \"pages.create\" '((\"title\" . \"Nope\")))))))\n"
        "    (message (string-append (if (pair? tree) \"tree-ok\" \"tree-bad\") \":\" ins-err \":\" create-err)))))\n");

    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ApiBlockFixture f(registry);
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(notice);

    SECTION("full API capabilities: context, pages.get, blocks.insert, undo/redo, and message") {
        const int undoBefore = f.undoIndex();
        REQUIRE(f.run("org.example.api-insert", "insert-note", f.target(0)));
        REQUIRE(QTest::qWaitFor([&] { return !f.controller->property("busy").toBool(); }, 15000));
        INFO("notice: " << notice->property("kind").toString().toStdString()
                        << " | " << notice->property("message").toString().toStdString());
        CHECK(notice->property("kind").toString() == "message");
        CHECK(notice->property("message").toString() == "p1:accepted");

        REQUIRE(f.blockCount() == 3);
        CHECK(f.content(0) == "first block");
        CHECK(f.content(1) == "inserted on API Page");
        CHECK(f.content(2) == "second block");

        CHECK(f.undoIndex() == undoBefore + 1);
        QMetaObject::invokeMethod(f.model(), "undo");
        CHECK(f.blockCount() == 2);
        QMetaObject::invokeMethod(f.model(), "redo");
        REQUIRE(f.blockCount() == 3);
        CHECK(f.content(1) == "inserted on API Page");
    }

    SECTION("workspace.read only: tree.get succeeds while blocks.insert and pages.create get permission-denied") {
        REQUIRE(f.run("org.example.api-insert", "read-only", f.target(0)));
        REQUIRE(QTest::qWaitFor([&] { return !f.controller->property("busy").toBool(); }, 15000));
        INFO("notice: " << notice->property("kind").toString().toStdString()
                        << " | " << notice->property("message").toString().toStdString());
        CHECK(notice->property("kind").toString() == "message");
        CHECK(notice->property("message").toString() == "tree-ok:permission-denied:permission-denied");
        CHECK(f.blockCount() == 2);
    }
}

#if defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)
TEST_CASE("QML: Gambit extension command inserts a block via Application API",
          "[extension-commands][script-api][gambit]") {
    EnvOverride gambit("ZINC_EXTENSION_HOST_GAMBIT", ZINC_EXTENSION_GAMBIT_HOST_PATH);
    EnvOverride noInit("ZINC_GAMBIT_NO_INIT", "1");
    QTemporaryDir root;
    writePackage(
        root.path(), "gambit-api",
        R"({"id":"org.example.gambit-api","version":"1.0.0","apiVersion":1,"name":"Gambit API",
            "runtime":"gambit","entry":"main.scm",
            "commands":[{"id":"insert","title":"Gambit Insert",
                         "capabilities":["document.write","context.read"]}]})",
        "(define-command \"insert\" (lambda ()\n"
        "  (let* ((ctx (zinc-context))\n"
        "         (pid (cdr (assoc \"pageId\" ctx))))\n"
        "    (zinc-call \"blocks.insert\"\n"
        "      (list (cons \"position\" \"after\")\n"
        "            (cons \"target\" (list (cons \"kind\" \"origin\")))\n"
        "            (cons \"blocks\" (vector (list (cons \"type\" \"code\")\n"
        "                                         (cons \"text\" \"from gambit command\")\n"
        "                                         (cons \"language\" \"\"))))))\n"
        "    (message (string-append \"gambit:\" pid)))))\n");

    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    ApiBlockFixture f(registry);
    auto* notice = f.host->findChild<QObject*>("extensionCommandNotice");
    REQUIRE(notice);

    REQUIRE(f.run("org.example.gambit-api", "insert", f.target(0)));
    REQUIRE(QTest::qWaitFor([&] { return !f.controller->property("busy").toBool(); }, 15000));
    INFO("notice: " << notice->property("kind").toString().toStdString()
                    << " | " << notice->property("message").toString().toStdString());
    CHECK(notice->property("kind").toString() == "message");
    CHECK(notice->property("message").toString() == "gambit:p1");

    REQUIRE(f.blockCount() == 3);
    CHECK(f.blockType(1) == "code");
    CHECK(f.content(1) == "from gambit command");
    CHECK(f.content(2) == "second block");
}
#endif

#endif

TEST_CASE("QML: Markdown editor announces a successful save so the edit is pushed to peers",
          "[markdown][content-saved]") {
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    MarkdownFixture f(registry, "one");
    auto* store = f.engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->resetDatabase());
    const auto pageId = store->createPage(QStringLiteral("Saved page"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    f.editor->setProperty("pageId", pageId);

    QSignalSpy saved(f.editor, SIGNAL(contentSaved(QString)));
    REQUIRE(saved.isValid());
    f.area->setProperty("text", QStringLiteral("one\ntwo"));
    QVariant ok;
    REQUIRE(QMetaObject::invokeMethod(f.editor, "saveBlocks", Q_RETURN_ARG(QVariant, ok)));
    REQUIRE(ok.toBool());
    REQUIRE(saved.count() == 1);
    CHECK(saved.first().first().toString() == pageId);
    CHECK(store->getPageContentMarkdown(pageId) == QStringLiteral("one\ntwo"));

    // A read-only editor saves nothing and announces nothing.
    f.editor->setProperty("readOnly", true);
    REQUIRE(QMetaObject::invokeMethod(f.editor, "saveBlocks", Q_RETURN_ARG(QVariant, ok)));
    CHECK_FALSE(ok.toBool());
    CHECK(saved.count() == 1);
}

TEST_CASE("QML: Main pushes Markdown-mode saves to peers", "[markdown][content-saved]") {
    QFile file(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString main = QString::fromUtf8(file.readAll());
    const QString handler = QStringLiteral("onContentSaved: function(pageId) { root.scheduleOutgoingSnapshot() }");
    // The docked and the popped-out Markdown editors, as well as the block editors, are wired.
    for (const auto& id : {QStringLiteral("id: markdownEditor"), QStringLiteral("id: poppedMarkdownEditor")}) {
        const auto at = main.indexOf(id);
        REQUIRE(at > 0);
        const auto start = main.lastIndexOf(QStringLiteral("MarkdownEditor {"), at);
        REQUIRE(start >= 0);
        CHECK(main.mid(start, at - start).contains(handler));
    }
}
