// Scheme REPL cells in the block editor (plan/scheme-repl.md).

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/catch_approx.hpp>

#include <QClipboard>
#include <QColor>
#include <QWheelEvent>
#include <array>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>
#include <QStandardPaths>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>
#include <QWindow>

#include <algorithm>
#include <memory>

#include "extensions/PackageTrust.hpp"
#include "ui/DataStore.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/SchemeReplController.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::SchemeReplController;

#if defined(ZINC_EXTENSION_HOST_PATH)

namespace {

QStringList kinds(const QVariantList& transcript) {
    QStringList out;
    for (const QVariant& e : transcript) out.append(e.toMap().value("kind").toString());
    return out;
}

QString lastText(const QVariantList& transcript, const QString& kind) {
    for (auto it = transcript.crbegin(); it != transcript.crend(); ++it) {
        const QVariantMap e = it->toMap();
        if (e.value("kind").toString() == kind) return e.value("text").toString();
    }
    return {};
}

void useHelper(SchemeReplController& controller) {
    controller.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    REQUIRE(controller.available());
}

bool runAndWait(SchemeReplController& controller, const QString& cell, const QString& source) {
    if (!controller.run(cell, source)) return false;
    return QTest::qWaitFor([&] { return !controller.isRunning(cell); }, 15000);
}

struct SessionLimit {
    explicit SessionLimit(int count) : previous(SchemeReplController::maxSessions()) {
        SchemeReplController::setMaxSessions(count);
    }
    ~SessionLimit() { SchemeReplController::setMaxSessions(previous); }
    int previous;
};

}  // namespace

TEST_CASE("SchemeReplController keeps definitions per cell", "[repl]") {
    SchemeReplController controller;
    useHelper(controller);
    QSignalSpy changed(&controller, &SchemeReplController::transcriptChanged);

    REQUIRE(runAndWait(controller, "cell-a", "(define radius 3)"));
    REQUIRE(runAndWait(controller, "cell-a", "(display \"area: \") (* radius radius)"));
    const QVariantList a = controller.transcript("cell-a");
    CHECK(kinds(a) == QStringList{"input", "input", "output", "value"});
    CHECK(lastText(a, "output") == "area: ");
    CHECK(lastText(a, "value") == "9");
    CHECK(changed.count() >= 3);
    CHECK(controller.transcriptText("cell-a") ==
          "> (define radius 3)\n> (display \"area: \") (* radius radius)\narea: \n=> 9");

    // Another cell is another session.
    REQUIRE(runAndWait(controller, "cell-b", "radius"));
    CHECK(kinds(controller.transcript("cell-b")) == QStringList{"input", "error"});
    CHECK(lastText(controller.transcript("cell-b"), "error").startsWith("Line 1: "));
    CHECK(controller.transcript("cell-a").size() == 4);
}

TEST_CASE("SchemeReplController runs one evaluation per cell and stops it", "[repl]") {
    SchemeReplController controller;
    useHelper(controller);
    QSignalSpy running(&controller, &SchemeReplController::runningChanged);

    REQUIRE(runAndWait(controller, "c", "(define x 1)"));
    REQUIRE(controller.run("c", "(let loop () (loop))"));
    CHECK(controller.isRunning("c"));
    CHECK_FALSE(controller.run("c", "x"));  // busy
    controller.stop("c");
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("c"); }, 5000));
    const QVariantList t = controller.transcript("c");
    CHECK(kinds(t).mid(t.size() - 2) == QStringList{"error", "notice"});
    CHECK_FALSE(controller.hasSession("c"));

    // The next run starts fresh: x is gone.
    REQUIRE(runAndWait(controller, "c", "x"));
    CHECK(lastText(controller.transcript("c"), "error").contains("x"));
    CHECK(running.count() >= 6);
}

TEST_CASE("SchemeReplController times out and restarts", "[repl][timeout]") {
    SchemeReplController controller;
    useHelper(controller);
    controller.setTimeoutMs(300);
    REQUIRE(runAndWait(controller, "c", "(let loop () (loop))"));
    const QVariantList t = controller.transcript("c");
    CHECK(kinds(t) == QStringList{"input", "error", "notice"});
    CHECK(lastText(t, "error").startsWith("Stopped"));
    REQUIRE(runAndWait(controller, "c", "(+ 1 2)"));
    CHECK(lastText(controller.transcript("c"), "value") == "3");
}

TEST_CASE("SchemeReplController limits helper processes", "[repl]") {
    SessionLimit limit(2);
    SchemeReplController first;
    SchemeReplController second;
    useHelper(first);
    useHelper(second);

    REQUIRE(runAndWait(first, "a", "1"));
    REQUIRE(runAndWait(second, "b", "2"));
    CHECK(SchemeReplController::liveSessionCount() == 2);
    CHECK_FALSE(second.run("c", "3"));
    CHECK(kinds(second.transcript("c")) == QStringList{"error"});
    // A cell with a session keeps running.
    REQUIRE(runAndWait(first, "a", "4"));

    first.release("a");
    CHECK(SchemeReplController::liveSessionCount() == 1);
    CHECK(first.transcript("a").isEmpty());
    REQUIRE(runAndWait(second, "c", "5"));
    CHECK(lastText(second.transcript("c"), "value") == "5");
}

TEST_CASE("SchemeReplController releases cells that left the page", "[repl]") {
    SchemeReplController controller;
    useHelper(controller);
    REQUIRE(runAndWait(controller, "keep", "1"));
    REQUIRE(runAndWait(controller, "gone", "2"));
    REQUIRE(controller.run("gone", "(let loop () (loop))"));
    QSignalSpy running(&controller, &SchemeReplController::runningChanged);

    controller.retainOnly({"keep"});
    CHECK(controller.cellIds() == QStringList{"keep"});
    CHECK(running.count() == 1);  // the deleted cell's run ended
    CHECK(controller.hasSession("keep"));

    controller.releaseAll();
    CHECK(controller.cellIds().isEmpty());
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("SchemeReplController caps the transcript", "[repl][limits]") {
    SchemeReplController controller;
    useHelper(controller);
    REQUIRE(runAndWait(controller, "c", "(dotimes (i 20000) (display \"xyz\")) 'done"));
    const QVariantList t = controller.transcript("c");
    CHECK(kinds(t) == QStringList{"input", "output", "value", "notice"});
    for (int i = 0; i < 30; ++i) {
        REQUIRE(runAndWait(controller, "c", "(dotimes (i 20000) (display \"xyz\")) 'done"));
    }
    qsizetype chars = 0;
    for (const QVariant& e : controller.transcript("c")) chars += e.toMap().value("text").toString().size();
    CHECK(chars <= 256 * 1024);
}


TEST_CASE("SchemeReplController: a Gambit cell without the Gambit helper shows an error",
          "[repl][gambit]") {
    SchemeReplController controller;
    useHelper(controller);
    controller.setGambitHelperProgram("/nonexistent/zinc-extension-host-gambit");
    CHECK(controller.available());
    CHECK_FALSE(controller.gambitAvailable());
    CHECK_FALSE(controller.run("g", "(+ 1 2)", "zinc-repl-gambit"));
    const QVariantList t = controller.transcript("g");
    REQUIRE(t.size() == 1);
    CHECK(kinds(t) == QStringList{"error"});
    CHECK(lastText(t, "error").contains("zinc-extension-host-gambit"));
    CHECK_FALSE(controller.hasSession("g"));
    // A Biwa cell (explicit or by default) still works.
    REQUIRE(controller.run("b", "(+ 1 2)", "zinc-repl"));
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("b"); }, 15000));
    CHECK(lastText(controller.transcript("b"), "value") == "3");
    REQUIRE(runAndWait(controller, "b2", "(+ 2 2)"));
    CHECK(lastText(controller.transcript("b2"), "value") == "4");
}

#endif  // ZINC_EXTENSION_HOST_PATH


TEST_CASE("SchemeReplController without a helper runs nothing", "[repl]") {
    SchemeReplController controller;
    controller.setHelperProgram(QStringLiteral("/nonexistent/zinc-extension-host"));
    CHECK_FALSE(controller.available());
    CHECK_FALSE(controller.run("c", "(+ 1 2)"));
    CHECK_FALSE(controller.isRunning("c"));
    CHECK_FALSE(controller.hasSession("c"));
}

#if defined(ZINC_EXTENSION_HOST_PATH)
TEST_CASE("SchemeReplController keeps a renamed cell's session", "[repl]") {
    SchemeReplController controller;
    controller.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    REQUIRE(controller.run("old", "(define y 5)"));
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("old"); }, 15000));

    // Rename while an evaluation runs: its result lands under the new ID.
    REQUIRE(controller.run("old", "(* y 2)"));
    REQUIRE(controller.renameCell("old", "new"));
    CHECK_FALSE(controller.renameCell("missing", "x"));
    CHECK(controller.isRunning("new"));
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("new"); }, 15000));
    CHECK(controller.transcript("old").isEmpty());
    const QVariantList t = controller.transcript("new");
    REQUIRE(t.size() == 3);
    CHECK(t.last().toMap().value("text").toString() == "10");
    CHECK(controller.cellIds() == QStringList{"new"});
}
#endif

// ---- Editor ---------------------------------------------------------------------------------

namespace {

struct HelperEnv {
    explicit HelperEnv(const QByteArray& path) : had(qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST")),
                                                 previous(qgetenv("ZINC_EXTENSION_HOST")) {
        qputenv("ZINC_EXTENSION_HOST", path);
    }
    ~HelperEnv() {
        if (had) qputenv("ZINC_EXTENSION_HOST", previous);
        else qunsetenv("ZINC_EXTENSION_HOST");
    }
    bool had;
    QByteArray previous;
};

struct GambitHelperEnv {
    explicit GambitHelperEnv(const QByteArray& path)
        : had(qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST_GAMBIT")),
          previous(qgetenv("ZINC_EXTENSION_HOST_GAMBIT")) {
        qputenv("ZINC_EXTENSION_HOST_GAMBIT", path);
    }
    ~GambitHelperEnv() {
        if (had) qputenv("ZINC_EXTENSION_HOST_GAMBIT", previous);
        else qunsetenv("ZINC_EXTENSION_HOST_GAMBIT");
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

// An editor showing paragraph "a", REPL cell "r" and paragraph "c".
// With a tabId, the editor belongs to that tab and page, so its REPL sessions outlive the editor.
std::unique_ptr<QObject> createEditorHost(QQmlEngine& engine, const QString& tabId = {},
                                          const QString& pageId = {}, QObject* registry = nullptr) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    QString tabInit = tabId.isEmpty() ? QString()
        : QStringLiteral("cursorTabId: \"%1\"; pageId: \"%2\";").arg(tabId, pageId);
    if (registry) {
        engine.rootContext()->setContextProperty(QStringLiteral("testRegistry"), registry);
        tabInit += QStringLiteral(" extensionRegistry: testRegistry;");
    }
    const QString source = QStringLiteral(R"qml(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 700; visible: true
            property alias editor: editor
            BlockEditor { id: editor; objectName: "blockEditor"; %1 anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({blockId: "a", blockType: "paragraph", content: ""})
                editor.blocksModel.append({blockId: "r", blockType: "code", language: "zinc-repl",
                                           content: "(define radius 3)"})
                editor.blocksModel.append({blockId: "c", blockType: "paragraph", content: "After"})
            }
        }
    )qml").arg(tabInit);
    component.setData(source.toUtf8(),
                      QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SchemeReplEditorHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        QStringList lines;
        for (const auto& e : component.errors()) lines.append(e.toString());
        FAIL(lines.join('\n').toStdString());
    }
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(150);
    return host;
}

bool reloadFromMarkdown(QObject* host, const QString& markdown) {
    auto* model = host->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(model);
    bool ok = false;
    REQUIRE(QMetaObject::invokeMethod(model, "loadFromMarkdown", Q_RETURN_ARG(bool, ok),
                                      Q_ARG(QString, markdown)));
    return ok;
}

void typeText(QWindow* window, const char* text) {
    for (const char* c = text; *c; ++c) QTest::keyClick(window, *c);
}

QObject* editorOf(QObject* host) {
    return host->property("editor").value<QObject*>();
}

QObject* blockControlAt(QObject* editor, int index) {
    return evalIn(editor, QStringLiteral("blockItemAt(%1).blockControl").arg(index)).value<QObject*>();
}

}  // namespace

TEST_CASE("QML: the slash menu offers the Scheme REPL only where it can run", "[repl][slashmenu]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nItem { SlashMenu { id: menu; objectName: \"slashMenu\" } }\n",
                      QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SlashMenuReplHost.qml")));
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(menu);
    const auto typesFor = [&](const QString& filter) {
        menu->setProperty("filterText", filter);
        QMetaObject::invokeMethod(menu, "updateFilteredCommands");
        QStringList types;
        for (const QVariant& c : menu->property("filteredCommands").toList()) {
            types.append(c.toMap().value("type").toString());
        }
        return types;
    };
    // Choices come from the providers handed in (the registry's available ones), nothing else.
    CHECK_FALSE(typesFor("repl").contains("repl"));
    const auto provider = [](const char* id, const char* fence, const char* label, const char* keywords) {
        return QVariantMap{{"id", id}, {"fence", fence}, {"label", label},
                           {"description", "d"}, {"keywords", keywords}, {"available", true}};
    };
    const QVariantMap biwa = provider("biwa", "zinc-repl", "Scheme REPL", "scheme lisp eval interpreter");
    const QVariantMap gambit = provider("gambit", "zinc-repl-gambit", "Scheme REPL (Gambit)",
                                        "scheme lisp gambit experimental");
    menu->setProperty("replProviders", QVariantList{biwa});
    for (const QString& filter : {QStringLiteral("repl"), QStringLiteral("REPL"), QStringLiteral("scheme"),
                                  QStringLiteral("lisp")}) {
        INFO(filter.toStdString());
        const QStringList types = typesFor(filter);
        REQUIRE_FALSE(types.isEmpty());
        CHECK(types.first() == "repl");
        CHECK(types.size() == 1);
    }
    menu->setProperty("replProviders", QVariantList{biwa, gambit});
    const auto fencesFor = [&](const QString& filter) {
        menu->setProperty("filterText", filter);
        QMetaObject::invokeMethod(menu, "updateFilteredCommands");
        QStringList fences;
        for (const QVariant& c : menu->property("filteredCommands").toList()) {
            fences.append(c.toMap().value("fence").toString());
        }
        return fences;
    };
    CHECK(fencesFor("gambit") == QStringList{"zinc-repl-gambit"});
    CHECK(fencesFor("repl") == QStringList{"zinc-repl", "zinc-repl-gambit"});
    // The REPL commands follow "Code".
    menu->setProperty("filterText", "");
    QMetaObject::invokeMethod(menu, "updateFilteredCommands");
    QStringList all;
    for (const QVariant& c : menu->property("filteredCommands").toList()) all.append(c.toMap().value("type").toString());
    const int codeAt = all.indexOf("code");
    REQUIRE(codeAt >= 0);
    CHECK(all.mid(codeAt + 1, 2) == QStringList{"repl", "repl"});
}

TEST_CASE("SchemeReplController exposes the provider registry", "[repl][repl-providers]") {
    SchemeReplController controller;
    controller.setHelperProgram(QStringLiteral("/nonexistent/biwa"));
    controller.setGambitHelperProgram(QStringLiteral("/nonexistent/gambit"));
    const QVariantList providers = controller.providers();
    REQUIRE(providers.size() == 2);
    CHECK(providers[0].toMap().value("id") == "biwa");
    CHECK(providers[0].toMap().value("fence") == "zinc-repl");
    CHECK(providers[1].toMap().value("id") == "gambit");
    CHECK(providers[1].toMap().value("fence") == "zinc-repl-gambit");
    CHECK(providers[1].toMap().value("badge") == "Gambit");
    CHECK_FALSE(providers[0].toMap().value("available").toBool());
    CHECK_FALSE(controller.anyProviderAvailable());
    CHECK(controller.isReplFence("zinc-repl"));
    CHECK(controller.isReplFence("zinc-repl-gambit"));
    CHECK_FALSE(controller.isReplFence("scheme"));
    CHECK_FALSE(controller.isReplFence(""));
    CHECK(controller.providerForFence("zinc-repl-gambit").value("id") == "gambit");
    CHECK(controller.providerForFence("python").isEmpty());
}

#if defined(ZINC_EXTENSION_HOST_PATH)

TEST_CASE("QML: /repl turns a block into a focused Scheme REPL cell", "[repl][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(evalIn(editor, "replController.available").toBool());
    auto* slashMenu = host->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(slashMenu);
    CHECK(slashMenu->property("replProviders").toList().size() == 1);

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    slashMenu->setProperty("currentBlockIndex", 0);
    QVariantMap command{{"type", "repl"}, {"providerId", "biwa"}, {"fence", "zinc-repl"}, {"label", "Scheme REPL"}};
    REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, command)));
    QTest::qWait(150);

    CHECK(evalIn(editor, "JSON.stringify([blocksModel.get(0).blockType, blocksModel.get(0).language])").toString()
          == R"(["code","zinc-repl"])");
    auto* cell = blockControlAt(editor, 0);
    REQUIRE(cell);
    CHECK(cell->objectName() == "replBlock");
    auto* input = cell->property("textControl").value<QQuickItem*>();
    REQUIRE(input);
    CHECK(window->activeFocusItem() == input);

    // Return adds a line; it does not run.
    typeText(window, "(+ 1");
    QTest::keyClick(window, Qt::Key_Return);
    typeText(window, "2)");
    QTest::qWait(50);
    CHECK(input->property("text").toString() == "(+ 1\n2)");
    CHECK(evalIn(editor, "replController.cellIds().length").toInt() == 0);

    // Ctrl+Return runs the whole input.
    const QString id = evalIn(editor, "blocksModel.get(0).blockId").toString();
    QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
    REQUIRE(QTest::qWaitFor([&] {
        return cell->property("entries").toList().size() >= 2 && !cell->property("running").toBool();
    }, 15000));
    const QVariantList entries = cell->property("entries").toList();
    CHECK(entries.last().toMap().value("text").toString() == "3");
    CHECK(input->property("text").toString() == "(+ 1\n2)");
    CHECK(evalIn(editor, QStringLiteral("replController.hasSession('%1')").arg(id)).toBool());
}

TEST_CASE("QML: opening a page with a REPL cell runs nothing, and its source round-trips",
          "[repl][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    CHECK(cell->objectName() == "replBlock");
    CHECK(cell->property("entries").toList().isEmpty());
    QTest::qWait(300);
    CHECK(evalIn(editor, "replController.cellIds().length").toInt() == 0);
    CHECK(SchemeReplController::liveSessionCount() == 0);

    const QString markdown = evalIn(editor, "blocksModel.serializeContentToMarkdown()").toString();
    CHECK(markdown.contains("```zinc-repl\n(define radius 3)\n```"));
    REQUIRE(reloadFromMarkdown(host.get(), markdown));
    QTest::qWait(300);
    const int index = evalIn(editor, "replCellIds().length === 1 ? "
                                     "[...Array(blocksModel.count).keys()].find(i => blocksModel.get(i).language === 'zinc-repl') : -1").toInt();
    REQUIRE(index >= 0);
    auto* reopened = blockControlAt(editor, index);
    REQUIRE(reopened);
    CHECK(reopened->objectName() == "replBlock");
    CHECK(reopened->property("textControl").value<QObject*>()->property("text").toString() == "(define radius 3)");
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("QML: REPL definitions survive reloads and moves; deleting the cell ends its session",
          "[repl][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(QMetaObject::invokeMethod(cell, "runInput"));
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "replController.hasSession('r') && !replController.isRunning('r')").toBool(); }, 15000));

    // A move keeps the block ID.
    evalIn(editor, "blocksModel.move(1, 0)");
    QTest::qWait(350);
    CHECK(evalIn(editor, "replController.hasSession('r')").toBool());

    // A full reload gives blocks new IDs; the cell keeps its session by position.
    const QString markdown = evalIn(editor, "blocksModel.serializeContentToMarkdown()").toString();
    REQUIRE(reloadFromMarkdown(host.get(), markdown));
    QTest::qWait(350);
    const QString newId = evalIn(editor, "blocksModel.get(0).blockId").toString();
    CHECK(newId != "r");
    CHECK(evalIn(editor, QStringLiteral("replController.hasSession('%1')").arg(newId)).toBool());
    auto* reloaded = blockControlAt(editor, 0);
    REQUIRE(reloaded);
    reloaded->property("textControl").value<QObject*>()->setProperty("text", "(* radius radius)");
    REQUIRE(QMetaObject::invokeMethod(reloaded, "runInput"));
    REQUIRE(QTest::qWaitFor([&] { return !reloaded->property("running").toBool(); }, 15000));
    CHECK(reloaded->property("entries").toList().last().toMap().value("text").toString() == "9");

    // Deleting the cell while it runs releases its helper.
    reloaded->property("textControl").value<QObject*>()->setProperty("text", "(let loop () (loop))");
    REQUIRE(QMetaObject::invokeMethod(reloaded, "runInput"));
    CHECK(reloaded->property("running").toBool());
    evalIn(editor, "blocksModel.remove(0)");
    QTest::qWait(400);
    CHECK(evalIn(editor, "replController.cellIds().length").toInt() == 0);
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("QML: changing a REPL cell's fence ends its session; the cell keeps rendering as a cell",
          "[repl][repl-providers][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(QMetaObject::invokeMethod(cell, "runInput"));
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "replController.hasSession('r') && !replController.isRunning('r')").toBool(); }, 15000));
    CHECK(evalIn(editor, "replController.cellProviderId('r')").toString() == "biwa");

    // Unchanged language: the session stays.
    evalIn(editor, "blocksModel.setProperty(1, 'language', 'zinc-repl')");
    QTest::qWait(400);
    CHECK(evalIn(editor, "replController.hasSession('r')").toBool());

    // A language that is no REPL fence ends it, and the transcript says so.
    evalIn(editor, "blocksModel.setProperty(1, 'language', 'python')");
    QTest::qWait(400);
    CHECK_FALSE(evalIn(editor, "replController.hasSession('r')").toBool());
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("SchemeReplController: a session ends when its cell's fence moves to another provider",
          "[repl][repl-providers]") {
    SchemeReplController controller;
    useHelper(controller);
    REQUIRE(runAndWait(controller, "c", "(define x 1)"));
    CHECK(controller.cellProviderId("c") == "biwa");
    CHECK(controller.hasSession("c"));

    controller.reconcileProviders({{"c", "zinc-repl"}});  // same provider: untouched
    CHECK(controller.hasSession("c"));
    controller.reconcileProviders({{"other", "python"}});  // unrelated cell: untouched
    CHECK(controller.hasSession("c"));

    controller.reconcileProviders({{"c", "zinc-repl-gambit"}});
    CHECK_FALSE(controller.hasSession("c"));
    CHECK(controller.cellProviderId("c").isEmpty());
    CHECK(lastText(controller.transcript("c"), "notice").contains("Definitions"));
    CHECK(controller.transcript("c").last().toMap().value("kind") == "notice");

    REQUIRE(runAndWait(controller, "c", "(define y 2)"));
    controller.reconcileProviders({{"c", ""}});  // no longer a code block
    CHECK_FALSE(controller.hasSession("c"));
}

TEST_CASE("QML: REPL cell without a saved layout opens Beside; saved Below stays",
          "[repl][blockeditor][layout]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    CHECK(cell->property("placement").toString() == "beside");
    CHECK(cell->property("dockedPlacement").toString() == "beside");
    evalIn(editor, "setReplLayout('r', {placement: 'below', dockedPlacement: 'below'})");
    REQUIRE(QMetaObject::invokeMethod(cell, "loadLayout"));
    CHECK(cell->property("placement").toString() == "below");
    CHECK(cell->property("dockedPlacement").toString() == "below");
}

TEST_CASE("QML: REPL output placements share one transcript, also while running",
          "[repl][blockeditor][layout]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    auto* input = cell->property("textControl").value<QObject*>();
    input->setProperty("text", "(display \"tick\") (let loop () (loop))");
    REQUIRE(QMetaObject::invokeMethod(cell, "runInput"));
    CHECK(cell->property("running").toBool());

    auto* docked = cell->findChild<QQuickItem*>(QStringLiteral("replDockedOutput"));
    REQUIRE(docked);
    CHECK(docked->isVisible());

    REQUIRE(QMetaObject::invokeMethod(cell, "setPlacement", Q_ARG(QVariant, QStringLiteral("beside"))));
    QTest::qWait(50);
    auto* handle = cell->findChild<QQuickItem*>(QStringLiteral("replSplitHandle"));
    REQUIRE(handle);
    CHECK(handle->isVisible());
    auto* inputBlock = cell->property("inputBlock").value<QQuickItem*>();
    REQUIRE(inputBlock);
    CHECK(inputBlock->width() < cell->property("width").toReal() * 0.75);
    CHECK(docked->isVisible());
    CHECK(docked->x() >= inputBlock->width());
    CHECK(evalIn(editor, "replLayoutFor('r').placement").toString() == "beside");

    REQUIRE(QMetaObject::invokeMethod(cell, "setPlacement", Q_ARG(QVariant, QStringLiteral("window"))));
    QTest::qWait(100);
    auto* window = cell->property("outputWindow").value<QWindow*>();
    REQUIRE(window);
    CHECK(window->isVisible());
    CHECK_FALSE(docked->isVisible());
    CHECK(inputBlock->isVisible());
    // The input and Run stay in place.
    auto* run = cell->findChild<QObject*>(QStringLiteral("replRunButton"));
    REQUIRE(run);
    CHECK(run->property("visible").toBool());

    // Stopping while popped out reaches the window's pane too.
    REQUIRE(QMetaObject::invokeMethod(cell, "stopRun"));
    REQUIRE(QTest::qWaitFor([&] { return !cell->property("running").toBool(); }, 5000));
    auto* windowPane = cell->findChild<QObject*>(QStringLiteral("replWindowOutput"));
    REQUIRE(windowPane);
    CHECK(windowPane->property("entries").toList() == cell->property("entries").toList());
    CHECK(docked->property("entries").toList() == cell->property("entries").toList());
    CHECK(cell->property("entries").toList().size() >= 3);

    // Closing the window docks the output where it was.
    window->close();
    QTest::qWait(100);
    CHECK(cell->property("placement").toString() == "beside");
    CHECK_FALSE(window->isVisible());
    CHECK(docked->isVisible());

    // It pops out again after being closed.
    REQUIRE(QMetaObject::invokeMethod(cell, "setPlacement", Q_ARG(QVariant, QStringLiteral("window"))));
    QTest::qWait(100);
    CHECK(window->isVisible());
    REQUIRE(QMetaObject::invokeMethod(cell, "setPlacement", Q_ARG(QVariant, QStringLiteral("below"))));
    QTest::qWait(50);
    CHECK_FALSE(window->isVisible());
}

TEST_CASE("QML: REPL toolbar buttons use theme text and a fixed layout label",
          "[repl][blockeditor][toolbar]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    auto* placementButton = cell->findChild<QObject*>(QStringLiteral("replPlacementButton"));
    auto* clearButton = cell->findChild<QObject*>(QStringLiteral("replClearButton"));
    REQUIRE(placementButton);
    REQUIRE(clearButton);

    const auto labelColor = [](QObject* button) {
        auto* content = button->property("contentItem").value<QObject*>();
        REQUIRE(content);
        return content->property("color").value<QColor>();
    };

    // Dark theme: the labels are readable without hovering (theme text, not the
    // style's default dark grey). Clear is muted only while there is nothing to clear.
    evalIn(editor, "ThemeManager.setMode(ThemeManager.Mode.Dark)");
    const QColor darkText = evalIn(editor, "ThemeManager.text").value<QColor>();
    const QColor darkMuted = evalIn(editor, "ThemeManager.textMuted").value<QColor>();
    CHECK(labelColor(placementButton) == darkText);
    CHECK_FALSE(clearButton->property("enabled").toBool());
    CHECK(labelColor(clearButton) == darkMuted);
    cell->setProperty("entries", QVariantList{QVariantMap{{"kind", "output"}, {"text", "x"}}});
    CHECK(clearButton->property("enabled").toBool());
    CHECK(labelColor(clearButton) == darkText);

    evalIn(editor, "ThemeManager.setMode(ThemeManager.Mode.Light)");
    CHECK(labelColor(placementButton) == evalIn(editor, "ThemeManager.text").value<QColor>());
    evalIn(editor, "ThemeManager.setMode(ThemeManager.Mode.Dark)");

    // Every state stays readable and uses the theme's blue accent, never the
    // platform style's white fill: flat buttons tint blue on hover/press and keep
    // theme text; Run is filled blue with white text.
    auto* runButton = cell->findChild<QObject*>(QStringLiteral("replRunButton"));
    REQUIRE(runButton);
    const QColor accent = evalIn(editor, "ThemeManager.accent").value<QColor>();
    const QColor accentHover = evalIn(editor, "ThemeManager.accentHover").value<QColor>();
    const auto colorsFor = [&](QObject* button, bool hovered, bool pressed, bool enabled) {
        QVariant result;
        QVariantMap state{{"hovered", hovered}, {"pressed", pressed}, {"enabled", enabled}};
        REQUIRE(QMetaObject::invokeMethod(button, "colorsFor", Q_RETURN_ARG(QVariant, result),
                                          Q_ARG(QVariant, state)));
        const QVariantMap map = result.toMap();
        return std::array<QColor, 3>{map.value("fill").value<QColor>(), map.value("label").value<QColor>(),
                                     map.value("border").value<QColor>()};
    };
    for (const char* mode : {"Dark", "Light"}) {
        INFO(mode);
        evalIn(editor, QStringLiteral("ThemeManager.setMode(ThemeManager.Mode.%1)").arg(mode));
        const QColor text = evalIn(editor, "ThemeManager.text").value<QColor>();
        for (QObject* flat : {placementButton, clearButton}) {
            const auto rest = colorsFor(flat, false, false, true);
            CHECK(rest[0].alpha() == 0);
            CHECK(rest[1] == text);
            const auto hover = colorsFor(flat, true, false, true);
            CHECK(hover[0].alpha() > 0);
            CHECK(hover[0].alpha() < 255);
            CHECK(hover[0].rgb() == accent.rgb());
            CHECK(hover[1] == text);
            CHECK(hover[2] == accent);
            const auto down = colorsFor(flat, true, true, true);
            CHECK(down[0].rgb() == accent.rgb());
            CHECK(down[0].alpha() > hover[0].alpha());
            CHECK(down[1] == text);
        }
        const auto run = colorsFor(runButton, false, false, true);
        CHECK(run[0] == accent);
        CHECK(run[1] == QColor(Qt::white));
        CHECK(colorsFor(runButton, true, false, true)[0] == accentHover);
        CHECK(colorsFor(runButton, true, false, true)[1] == QColor(Qt::white));
    }
    evalIn(editor, "ThemeManager.setMode(ThemeManager.Mode.Dark)");

    // The placement button keeps one name whichever placement is chosen.
    const QString label = placementButton->property("text").toString();
    CHECK(label == QStringLiteral("Layout"));
    for (const char* placement : {"beside", "window", "below"}) {
        REQUIRE(QMetaObject::invokeMethod(cell, "setPlacement", Q_ARG(QVariant, QString::fromLatin1(placement))));
        QTest::qWait(50);
        CHECK(placementButton->property("text").toString() == label);
    }
}

TEST_CASE("QML: changing page releases the old page's REPL sessions", "[repl][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(QMetaObject::invokeMethod(cell, "runInput"));
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "replController.hasSession('r') && !replController.isRunning('r')").toBool(); }, 15000));
    editor->setProperty("pageId", QStringLiteral("another-page"));
    CHECK(evalIn(editor, "replController.cellIds().length").toInt() == 0);
    CHECK(SchemeReplController::liveSessionCount() == 0);
}


TEST_CASE("QML: REPL sessions follow their tab, not the editor showing it", "[repl][blockeditor][tabs]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    SchemeReplController owners;
    QQmlEngine engine;
    auto runCell = [](QObject* editor, const QString& text) {
        auto* cell = blockControlAt(editor, 1);
        REQUIRE(cell);
        cell->property("textControl").value<QObject*>()->setProperty("text", text);
        REQUIRE(QMetaObject::invokeMethod(cell, "runInput"));
    };
    auto lastEntry = [](QObject* editor) {
        return evalIn(editor, "replController.transcript('r')").toList().last().toMap();
    };

    auto first = createEditorHost(engine, "tab-1", "page-1");
    runCell(editorOf(first.get()), "(define radius 3)");
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editorOf(first.get()), "!replController.isRunning('r')").toBool(); }, 15000));
    first.reset();  // the tab's editor is destroyed; the tab stays open
    CHECK(SchemeReplController::liveSessionCount() == 1);

    // A rebuilt editor for the same tab and page finds the definitions and the transcript.
    auto second = createEditorHost(engine, "tab-1", "page-1");
    auto* editor = editorOf(second.get());
    CHECK(evalIn(editor, "replController.hasSession('r')").toBool());
    CHECK(evalIn(editor, "replController.transcript('r').length").toInt() > 0);
    runCell(editor, "(* radius radius)");
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "!replController.isRunning('r')").toBool(); }, 15000));
    CHECK(lastEntry(editor).value("text").toString() == "9");

    // A pending evaluation survives the editor too; its output lands while nobody shows it.
    runCell(editor, "(let loop () (loop))");
    CHECK(evalIn(editor, "replController.isRunning('r')").toBool());
    second.reset();
    CHECK(SchemeReplController::liveSessionCount() == 1);
    auto third = createEditorHost(engine, "tab-1", "page-1");
    editor = editorOf(third.get());
    CHECK(evalIn(editor, "replController.isRunning('r')").toBool());
    evalIn(editor, "replController.timeoutMs = 100");
    evalIn(editor, "replController.stop('r')");
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "!replController.isRunning('r')").toBool(); }, 15000));
    CHECK(lastEntry(editor).value("kind").toString() == "notice");

    // Navigating the tab to another page ends the sessions.
    runCell(editor, "(define x 1)");
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "!replController.isRunning('r')").toBool(); }, 15000));
    CHECK(SchemeReplController::liveSessionCount() == 1);
    editor->setProperty("pageId", QStringLiteral("page-2"));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(evalIn(editor, "replController.cellIds().length").toInt() == 0);
}

TEST_CASE("QML: closing a hidden tab ends its REPL sessions; hidden ones count toward the limit",
          "[repl][blockeditor][tabs]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    SessionLimit limit(1);
    QQmlEngine engine;
    SchemeReplController other;  // stands for another tab's cell
    useHelper(other);
    {
        auto hidden = createEditorHost(engine, "tab-hidden", "page-1");
        auto* editor = editorOf(hidden.get());
        REQUIRE(QMetaObject::invokeMethod(blockControlAt(editor, 1), "runInput"));
        REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "replController.hasSession('r')").toBool(); }, 15000));
    }  // editor gone, tab still open
    CHECK(SchemeReplController::liveSessionCount() == 1);
    CHECK_FALSE(other.run("x", "1"));  // the hidden session holds the only slot
    CHECK(kinds(other.transcript("x")) == QStringList{"error"});

    other.releaseTab("tab-hidden");  // the tab closes
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(runAndWait(other, "x", "1"));
}

TEST_CASE("QML: deleting a block ends its session in a tab-owned editor", "[repl][blockeditor][tabs]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "tab-del", "page-1");
    auto* editor = editorOf(host.get());
    REQUIRE(QMetaObject::invokeMethod(blockControlAt(editor, 1), "runInput"));
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "replController.hasSession('r')").toBool(); }, 15000));
    evalIn(editor, "blocksModel.remove(1)");
    QTest::qWait(400);
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

#endif  // ZINC_EXTENSION_HOST_PATH

TEST_CASE("QML: without the helper a REPL cell shows as a code block", "[repl][blockeditor]") {
    HelperEnv helper("/nonexistent/zinc-extension-host");
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    CHECK_FALSE(evalIn(editor, "replController.available").toBool());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    CHECK(cell->objectName() != "replBlock");
    CHECK(cell->property("textControl").value<QObject*>()->property("text").toString() == "(define radius 3)");
    auto* slashMenu = host->findChild<QObject*>(QStringLiteral("slashMenu"));
    CHECK(slashMenu->property("replProviders").toList().isEmpty());
}

#if defined(ZINC_EXTENSION_HOST_PATH)

TEST_CASE("QML: a Gambit REPL cell without the Gambit helper reports it", "[repl][gambit][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    GambitHelperEnv gambit("/nonexistent/zinc-extension-host-gambit");
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    CHECK(evalIn(editor, "replController.available").toBool());
    CHECK_FALSE(evalIn(editor, "replController.gambitAvailable").toBool());
    auto* slashMenu = host->findChild<QObject*>(QStringLiteral("slashMenu"));
    CHECK(slashMenu->property("replProviders").toList().size() == 1);  // Biwa only
}

#endif

#if defined(ZINC_EXTENSION_HOST_PATH) && defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)

TEST_CASE("SchemeReplController runs zinc-repl-gambit cells on Gambit", "[repl][gambit]") {
    SchemeReplController controller;
    useHelper(controller);
    controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    REQUIRE(controller.gambitAvailable());

    const auto runIn = [&](const QString& cell, const QString& src, const QString& lang) {
        if (!controller.run(cell, src, lang)) return false;
        return QTest::qWaitFor([&] { return !controller.isRunning(cell); }, 30000);
    };
    // Strings are code points on Gambit, UTF-16 units on Biwa.
    REQUIRE(runIn("g", "(string-length \"\xF0\x9F\x98\x80\")", "zinc-repl-gambit"));
    CHECK(lastText(controller.transcript("g"), "value") == "1");
    REQUIRE(runIn("b", "(string-length \"\xF0\x9F\x98\x80\")", "zinc-repl"));
    CHECK(lastText(controller.transcript("b"), "value") == "2");

    // Definitions persist per cell.
    REQUIRE(runIn("g", "(define radius 3)", "zinc-repl-gambit"));
    REQUIRE(runIn("g", "(* radius radius)", "zinc-repl-gambit"));
    CHECK(lastText(controller.transcript("g"), "value") == "9");
    REQUIRE(runIn("g2", "radius", "zinc-repl-gambit"));
    CHECK(lastText(controller.transcript("g2"), "error").contains("radius"));
}

TEST_CASE("QML: Gambit and Biwa REPL cells sit side by side", "[repl][gambit][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    GambitHelperEnv gambit(ZINC_EXTENSION_GAMBIT_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    CHECK(evalIn(editor, "replController.gambitAvailable").toBool());
    auto* slashMenu = host->findChild<QObject*>(QStringLiteral("slashMenu"));
    CHECK(slashMenu->property("replProviders").toList().size() == 2);

    evalIn(editor, "blocksModel.append({blockId: \"g\", blockType: \"code\", "
                   "language: \"zinc-repl-gambit\", content: \"(string-length \\\"\xF0\x9F\x98\x80\\\")\"})");
    QTest::qWait(150);
    auto* gambitCell = blockControlAt(editor, 3);
    REQUIRE(gambitCell);
    CHECK(gambitCell->objectName() == "replBlock");
    CHECK(gambitCell->property("codeLanguage").toString() == "zinc-repl-gambit");

    evalIn(gambitCell, "runInput()");
    QTest::qWaitFor([&] { return !evalIn(editor, "replController.isRunning(\"g\")").toBool() &&
                                 evalIn(editor, "replController.transcript(\"g\").length").toInt() > 1; }, 30000);
    const QVariantList t = evalIn(editor, "replController.transcript(\"g\")").toList();
    CHECK(lastText(t, "value") == "1");

    auto* biwaCell = blockControlAt(editor, 1);
    REQUIRE(biwaCell);
    CHECK(biwaCell->property("codeLanguage").toString() == "zinc-repl");
}


namespace {

struct EnvVarGuard {
    EnvVarGuard(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
    ~EnvVarGuard() { qunsetenv(name_); }
    const char* name_;
};

}  // namespace

TEST_CASE("SchemeReplController: gambitTimeoutMs defaults to unlimited and persists",
          "[repl][gambit]") {
    QSettings settings;
    const QVariant previous = settings.value(SchemeReplController::kGambitTimeoutSettingsKey);
    settings.remove(SchemeReplController::kGambitTimeoutSettingsKey);
    {
        SchemeReplController controller;
        CHECK(controller.gambitTimeoutMs() == 0);
        QSignalSpy changed(&controller, &SchemeReplController::gambitTimeoutMsChanged);
        controller.setGambitTimeoutMs(5000);
        CHECK(changed.count() == 1);
        controller.setGambitTimeoutMs(5000);
        CHECK(changed.count() == 1);
    }
    {
        SchemeReplController controller;  // a new controller reads the stored value
        CHECK(controller.gambitTimeoutMs() == 5000);
        controller.setGambitTimeoutMs(0);
        CHECK(controller.gambitTimeoutMs() == 0);
        controller.setGambitTimeoutMs(-7);
        CHECK(controller.gambitTimeoutMs() == 0);
    }
    if (previous.isValid()) settings.setValue(SchemeReplController::kGambitTimeoutSettingsKey, previous);
    else settings.remove(SchemeReplController::kGambitTimeoutSettingsKey);
}

TEST_CASE("SchemeReplController: a Gambit cell shows init output and init errors, then runs",
          "[repl][gambit][init]") {
    QTemporaryDir dir;
    const QString okInit = dir.filePath("ok.scm");
    const QString badInit = dir.filePath("bad.scm");
    {
        QFile f(okInit);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("(define from-init 7)\n(display \"init says hi\")\n");
        QFile g(badInit);
        REQUIRE(g.open(QIODevice::WriteOnly));
        g.write("(define x 1)\n(car 5)\n");
    }
    const QString lang = QStringLiteral("zinc-repl-gambit");
    {
        EnvVarGuard init("ZINC_GAMBIT_INIT", okInit.toUtf8());
        SchemeReplController controller;
        controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
        REQUIRE(controller.run("cell", "from-init", lang));
        REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("cell"); }, 30000));
        const QVariantList t = controller.transcript("cell");
        CHECK(kinds(t) == QStringList{"input", "output", "value"});
        CHECK(lastText(t, "output") == "init says hi");
        CHECK(lastText(t, "value") == "7");
        // The second run in the same session does not load init again.
        REQUIRE(controller.run("cell", "from-init", lang));
        REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("cell"); }, 30000));
        CHECK(kinds(controller.transcript("cell")) ==
              QStringList{"input", "output", "value", "input", "value"});
    }
    {
        EnvVarGuard init("ZINC_GAMBIT_INIT", badInit.toUtf8());
        SchemeReplController controller;
        controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
        REQUIRE(controller.run("cell", "(+ x 1)", lang));
        REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("cell"); }, 30000));
        const QVariantList t = controller.transcript("cell");
        CHECK(kinds(t) == QStringList{"input", "error", "value"});
        const QString error = lastText(t, "error");
        CHECK(error.contains(badInit));
        CHECK(error.contains("line 2"));
        CHECK(lastText(t, "value") == "2");  // x was defined before the failing form
    }
    {
        EnvVarGuard init("ZINC_GAMBIT_INIT", badInit.toUtf8());
        EnvVarGuard off("ZINC_GAMBIT_NO_INIT", "1");
        SchemeReplController controller;
        controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
        REQUIRE(controller.run("cell", "(+ 1 2)", lang));
        REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("cell"); }, 30000));
        CHECK(kinds(controller.transcript("cell")) == QStringList{"input", "value"});
    }
}

TEST_CASE("SchemeReplController: Stop during a long init leaves a notice naming the phase",
          "[repl][gambit][init]") {
    QTemporaryDir dir;
    const QString loopInit = dir.filePath("loop.scm");
    {
        QFile f(loopInit);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("(let loop () (loop))\n");
    }
    EnvVarGuard init("ZINC_GAMBIT_INIT", loopInit.toUtf8());
    SchemeReplController controller;
    controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    REQUIRE(controller.run("cell", "1", "zinc-repl-gambit"));
    QTest::qWait(600);
    CHECK(controller.isRunning("cell"));
    controller.stop("cell");
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("cell"); }, 5000));
    const QVariantList t = controller.transcript("cell");
    CHECK(kinds(t) == QStringList{"input", "error", "notice"});
    CHECK(lastText(t, "notice").contains("init file"));
    CHECK_FALSE(controller.hasSession("cell"));
}

#endif

// ---- External providers (plan/language-providers.md, milestone 2) ------------------------------

#if defined(ZINC_EXTENSION_HOST_PATH) && defined(ZINC_EXTENSION_FIXTURES_DIR)

namespace {

struct TrustEnv {
    explicit TrustEnv(bool on) {
        if (on) qputenv("ZINC_REPL_TRUST_EXTERNAL", "1");
        else qunsetenv("ZINC_REPL_TRUST_EXTERNAL");
    }
    ~TrustEnv() { qunsetenv("ZINC_REPL_TRUST_EXTERNAL"); }
};

// A packages folder holding a copy of the reference Python package.
bool installPythonPackage(const QString& root) {
    const QString source = QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/packages/python-repl");
    const QString target = QDir(root).filePath(QStringLiteral("python-repl"));
    if (!QDir().mkpath(target)) return false;
    for (const char* name : {"manifest.json", "adapter.py"}) {
        if (!QFile::copy(source + "/" + name, target + "/" + name)) return false;
    }
    return true;
}

QVariantMap externalProvider(QObject* editor) {
    for (const QVariant& p : evalIn(editor, "replController.providers").toList()) {
        if (p.toMap().value("external").toBool()) return p.toMap();
    }
    return {};
}

}  // namespace

TEST_CASE("QML: an external provider shows in /repl, renders, and runs once trusted",
          "[external-repl][repl][blockeditor]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    GambitHelperEnv gambit("/nonexistent/zinc-extension-host-gambit");
    QTemporaryDir packages;
    REQUIRE(installPythonPackage(packages.path()));
    zinc::ui::ExtensionRegistry registry(packages.path());
    const QString fence = QStringLiteral("zinc-repl:org.example.python-repl/python");

    SECTION("untrusted: listed greyed out with its reason, cannot be chosen, nothing runs") {
        TrustEnv trust(false);
        QQmlEngine engine;
        auto host = createEditorHost(engine, {}, {}, &registry);
        auto* editor = editorOf(host.get());
        auto* slashMenu = host->findChild<QObject*>(QStringLiteral("slashMenu"));
        REQUIRE(slashMenu);
        const QVariantMap provider = externalProvider(editor);
        REQUIRE_FALSE(provider.isEmpty());
        CHECK(provider.value("fence") == fence);
        CHECK(provider.value("label") == "Python");
        CHECK_FALSE(provider.value("available").toBool());
        CHECK(provider.value("unavailableReason") == "Not trusted yet");

        // Menu: Biwa (available) plus the greyed-out Python entry.
        QVariantList listed = slashMenu->property("replProviders").toList();
        REQUIRE(listed.size() == 2);
        QMetaObject::invokeMethod(slashMenu, "updateFilteredCommands");
        QVariantMap python;
        for (const QVariant& c : slashMenu->property("filteredCommands").toList()) {
            if (c.toMap().value("fence") == fence) python = c.toMap();
        }
        REQUIRE_FALSE(python.isEmpty());
        CHECK(python.value("disabled").toBool());
        CHECK(python.value("description") == "Not trusted yet");
        QSignalSpy selected(slashMenu, SIGNAL(commandSelected(QVariant)));
        QMetaObject::invokeMethod(slashMenu, "choose", Q_ARG(QVariant, python));
        CHECK(selected.count() == 0);

        // A cell with that fence still renders as a cell; Run explains instead of starting anything.
        evalIn(editor, QStringLiteral("blocksModel.append({blockId: 'p', blockType: 'code', language: '%1', "
                                      "content: 'x = 1'})").arg(fence));
        QTest::qWait(200);
        auto* cell = blockControlAt(editor, 3);
        REQUIRE(cell);
        CHECK(cell->objectName() == "replBlock");
        // The cell says why it cannot run and points to Settings; its input stays editable.
        auto* notice = cell->findChild<QQuickItem*>("replUnavailableNotice");
        REQUIRE(notice);
        CHECK(notice->isVisible());
        CHECK(cell->findChild<QQuickItem*>("replUnavailableText")->property("text").toString()
              == "Python cannot run yet: Not trusted yet");
        CHECK(cell->findChild<QQuickItem*>("replOpenSettingsButton"));
        QSignalSpy settingsRequested(editor, SIGNAL(extensionSettingsRequested()));
        QMetaObject::invokeMethod(cell->findChild<QObject*>("replOpenSettingsButton"), "clicked");
        CHECK(settingsRequested.count() == 1);
        evalIn(cell, "runInput()");
        QTest::qWait(100);
        const QVariantList t = evalIn(editor, "replController.transcript('p')").toList();
        REQUIRE_FALSE(t.isEmpty());
        CHECK(t.last().toMap().value("text").toString().contains("Not trusted yet"));
        CHECK(SchemeReplController::liveSessionCount() == 0);
    }

    SECTION("trusted: choose, render, run, share state, then disable") {
        TrustEnv trust(true);
        QQmlEngine engine;
        auto host = createEditorHost(engine, {}, {}, &registry);
        auto* editor = editorOf(host.get());
        auto* slashMenu = host->findChild<QObject*>(QStringLiteral("slashMenu"));
        REQUIRE(slashMenu);
        // Discovery, opening the page and building the picker started nothing.
        CHECK(SchemeReplController::liveSessionCount() == 0);
        const QVariantMap provider = externalProvider(editor);
        REQUIRE(provider.value("available").toBool());
        CHECK(provider.value("unavailableReason").toString().isEmpty());

        editor->setProperty("pendingSlashInline", false);
        editor->setProperty("pendingSlashBlockIndex", 0);
        slashMenu->setProperty("currentBlockIndex", 0);
        QVariantMap command{{"type", "repl"}, {"providerId", provider.value("id")}, {"fence", fence},
                            {"label", "Python"}};
        REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, command)));
        QTest::qWait(150);
        CHECK(evalIn(editor, "blocksModel.get(0).language").toString() == fence);
        auto* cell = blockControlAt(editor, 0);
        REQUIRE(cell);
        CHECK(cell->objectName() == "replBlock");

        const auto runCell = [&](const QString& code) {
            const QString id = evalIn(editor, "blocksModel.get(0).blockId").toString();
            REQUIRE(evalIn(editor, QStringLiteral("replController.run('%1', %2, '%3')")
                                       .arg(id, QString::fromUtf8(QJsonDocument(QJsonArray{code}).toJson(QJsonDocument::Compact)).mid(1).chopped(1), fence))
                        .toBool());
            REQUIRE(QTest::qWaitFor([&] { return !evalIn(editor, QStringLiteral("replController.isRunning('%1')").arg(id)).toBool(); }, 20000));
            return evalIn(editor, QStringLiteral("replController.transcript('%1')").arg(id)).toList();
        };
        runCell("x = 41\nprint('hi')");
        const QVariantList t = runCell("x + 1");
        CHECK(lastText(t, "value") == "42");
        CHECK(lastText(t, "output") == "hi\n");
        CHECK(SchemeReplController::liveSessionCount() == 1);
        // The cell shows the provider's badge.
        CHECK(evalIn(editor, QStringLiteral("replController.providerForFence('%1').badge").arg(fence)).toString() == "Python");

        // Disabling the package retires the provider: the cell becomes an ordinary code block
        // and its adapter process ends.
        REQUIRE(registry.setExtensionEnabled("org.example.python-repl", false));
        QTest::qWait(300);
        CHECK(externalProvider(editor).isEmpty());
        CHECK(slashMenu->property("replProviders").toList().size() == 1);
        CHECK(SchemeReplController::liveSessionCount() == 0);
        CHECK(blockControlAt(editor, 0)->objectName() != "replBlock");
        CHECK(evalIn(editor, "blocksModel.get(0).language").toString() == fence);  // the fence itself is kept
        // Enabling it again brings the provider back (a fresh session: definitions are gone).
        REQUIRE(registry.setExtensionEnabled("org.example.python-repl", true));
        QTest::qWait(300);
        CHECK_FALSE(externalProvider(editor).isEmpty());
        CHECK(blockControlAt(editor, 0)->objectName() == "replBlock");
        const QVariantList again = runCell("x");
        CHECK(lastText(again, "error").contains("NameError"));
    }
}

TEST_CASE("QML: a fence nobody provides stays an ordinary, editable code block",
          "[external-repl][repl][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir packages;  // no packages at all
    zinc::ui::ExtensionRegistry registry(packages.path());
    QQmlEngine engine;
    auto host = createEditorHost(engine, {}, {}, &registry);
    auto* editor = editorOf(host.get());
    evalIn(editor, "blocksModel.append({blockId: 'g', blockType: 'code', "
                   "language: 'zinc-repl:org.example.gone/lang', content: 'print(1)'})");
    QTest::qWait(150);
    auto* cell = blockControlAt(editor, 3);
    REQUIRE(cell);
    CHECK(cell->objectName() != "replBlock");
    CHECK(evalIn(editor, "replController.isReplFence('zinc-repl:org.example.gone/lang')").toBool() == false);
    const QString markdown = evalIn(editor, "blocksModel.serializeContentToMarkdown()").toString();
    CHECK(markdown.contains("```zinc-repl:org.example.gone/lang\nprint(1)\n```"));
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

#endif  // external providers

// ---- Installing external providers (plan/language-providers.md, milestone 3) --------------------

#if defined(ZINC_EXTENSION_HOST_PATH) && defined(ZINC_EXTENSION_FIXTURES_DIR)

namespace {

const QString kPythonFence = QStringLiteral("zinc-repl:org.example.python-repl/python");
const QString kPythonId = QStringLiteral("org.example.python-repl");

// A folder to install from: the reference package, with `adapterSuffix` appended to the adapter
// (a changed version of the same package).
QString makeSourcePackage(const QString& root, const QString& folder, const QByteArray& adapterSuffix = {}) {
    const QString source = QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/packages/python-repl");
    const QString target = QDir(root).filePath(folder);
    QDir().mkpath(target);
    for (const char* name : {"manifest.json", "adapter.py"}) {
        QFile::remove(target + "/" + name);
        REQUIRE(QFile::copy(source + "/" + name, target + "/" + name));
    }
    if (!adapterSuffix.isEmpty()) {
        QFile adapter(target + "/adapter.py");
        REQUIRE(adapter.open(QIODevice::Append));
        adapter.write(adapterSuffix);
    }
    return target;
}

bool installFrom(zinc::ui::ExtensionRegistry& registry, const QString& folder) {
    const QVariantMap prepared = registry.prepareInstall(folder);
    if (!prepared.value("ok").toBool()) {
        WARN(prepared.value("error").toString().toStdString());
        return false;
    }
    return registry.confirmInstall().value("ok").toBool();
}

QVariantList runCell(SchemeReplController& controller, const QString& cell, const QString& code,
                     const QString& fence = kPythonFence) {
    REQUIRE(controller.run(cell, code, fence));
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning(cell); }, 20000));
    return controller.transcript(cell);
}

QVariantMap providerOf(const SchemeReplController& controller) {
    return controller.providerForFence(kPythonFence);
}

struct EnvVar {
    EnvVar(const char* n, const QByteArray& value) : name(n), previous(qgetenv(n)), had(qEnvironmentVariableIsSet(n)) {
        qputenv(name, value);
    }
    ~EnvVar() {
        if (had) qputenv(name, previous);
        else qunsetenv(name);
    }
    const char* name;
    QByteArray previous;
    bool had;
};

QStringList hiddenIn(const QString& dir) {
    QStringList names = QDir(dir).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    names.erase(std::remove_if(names.begin(), names.end(), [](const QString& n) { return !n.startsWith('.'); }),
                names.end());
    return names;
}

}  // namespace

TEST_CASE("QML: install the reference package from a folder, trust it, run, stop, disable and enable",
          "[extension-install][external-repl][repl][blockeditor]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    GambitHelperEnv gambit("/nonexistent/zinc-extension-host-gambit");
    TrustEnv noOverride(false);  // real trust records, not the development override
    QTemporaryDir packages;
    QTemporaryDir sources;
    zinc::ui::ExtensionRegistry registry(packages.path());
    const QString source = makeSourcePackage(sources.path(), "python-repl");

    QQmlEngine engine;
    auto host = createEditorHost(engine, {}, {}, &registry);
    auto* editor = editorOf(host.get());
    CHECK(externalProvider(editor).isEmpty());

    // Step one: the folder is copied and validated; nothing is live and nothing runs.
    const QVariantMap prepared = registry.prepareInstall(source);
    REQUIRE(prepared.value("ok").toBool());
    const QVariantMap preview = prepared.value("preview").toMap();
    CHECK(preview.value("id") == kPythonId);
    CHECK(preview.value("name") == "Python REPL");
    CHECK(preview.value("version") == "0.1.0");
    CHECK_FALSE(preview.value("replaces").toBool());
    const QVariantMap provider = preview.value("providers").toList().value(0).toMap();
    CHECK(provider.value("label") == "Python");
    CHECK(provider.value("commandLine") == "python3 -u adapter.py");
    CHECK(provider.value("needsInterpreter").toBool());
    CHECK(provider.value("interpreterFound").toString() == QStandardPaths::findExecutable("python3"));
    CHECK(registry.installPending());
    CHECK(externalProvider(editor).isEmpty());
    CHECK(hiddenIn(packages.path()).size() == 1);  // the staging folder
    CHECK(SchemeReplController::liveSessionCount() == 0);

    // Cancel leaves nothing behind; prepare again and confirm.
    registry.cancelInstall();
    CHECK(hiddenIn(packages.path()).isEmpty());
    REQUIRE(registry.prepareInstall(source).value("ok").toBool());
    const QVariantMap confirmed = registry.confirmInstall();
    REQUIRE(confirmed.value("ok").toBool());
    CHECK(confirmed.value("trusted").toBool());
    CHECK(hiddenIn(packages.path()).isEmpty());
    CHECK(QFileInfo::exists(packages.path() + "/" + kPythonId + "/manifest.json"));

    // The install made the provider available, with no environment override and no processes.
    QTest::qWait(300);
    const QVariantMap listed = externalProvider(editor);
    REQUIRE_FALSE(listed.isEmpty());
    CHECK(listed.value("available").toBool());
    CHECK(SchemeReplController::liveSessionCount() == 0);

    evalIn(editor, QStringLiteral("blocksModel.append({blockId: 'p', blockType: 'code', language: '%1', "
                                  "content: 'x = 41'})").arg(kPythonFence));
    QTest::qWait(200);
    auto* cell = blockControlAt(editor, 3);
    REQUIRE(cell);
    CHECK(cell->objectName() == "replBlock");

    const auto run = [&](const QString& code) {
        REQUIRE(evalIn(editor, QStringLiteral("replController.run('p', %1, '%2')")
                                   .arg(QString::fromUtf8(QJsonDocument(QJsonArray{code}).toJson(QJsonDocument::Compact)).mid(1).chopped(1),
                                        kPythonFence)).toBool());
        REQUIRE(QTest::qWaitFor([&] { return !evalIn(editor, "replController.isRunning('p')").toBool(); }, 20000));
        return evalIn(editor, "replController.transcript('p')").toList();
    };
    run("x = 41");
    CHECK(lastText(run("x + 1"), "value") == "42");
    CHECK(SchemeReplController::liveSessionCount() == 1);

    // Stop ends the process and loses the definitions.
    REQUIRE(evalIn(editor, QStringLiteral("replController.run('p', 'import time\\ntime.sleep(30)', '%1')").arg(kPythonFence)).toBool());
    REQUIRE(QTest::qWaitFor([&] { return evalIn(editor, "replController.isRunning('p')").toBool(); }, 5000));
    evalIn(editor, "replController.stop('p')");
    REQUIRE(QTest::qWaitFor([&] { return !evalIn(editor, "replController.isRunning('p')").toBool(); }, 10000));
    CHECK(lastText(evalIn(editor, "replController.transcript('p')").toList(), "error") == "Stopped.");
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(lastText(run("x"), "error").contains("NameError"));

    // Disable: the cell becomes an ordinary code block and the process ends.
    run("x = 41");
    CHECK(SchemeReplController::liveSessionCount() == 1);
    REQUIRE(registry.setExtensionEnabled(kPythonId, false));
    QTest::qWait(300);
    CHECK(externalProvider(editor).isEmpty());
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(blockControlAt(editor, 3)->objectName() != "replBlock");
    CHECK(evalIn(editor, "blocksModel.get(3).language").toString() == kPythonFence);
    // Enable again: no new trust step, the cell is a cell again, with a fresh session.
    REQUIRE(registry.setExtensionEnabled(kPythonId, true));
    QTest::qWait(300);
    CHECK(externalProvider(editor).value("available").toBool());
    CHECK(blockControlAt(editor, 3)->objectName() == "replBlock");
    CHECK(lastText(run("x"), "error").contains("NameError"));
}

TEST_CASE("Extension install: files changed after trusting make the provider untrusted again",
          "[extension-install][external-repl]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    TrustEnv noOverride(false);
    QTemporaryDir packages;
    QTemporaryDir sources;
    zinc::ui::ExtensionRegistry registry(packages.path());
    SchemeReplController controller;
    controller.setRegistry(&registry);

    // Copied by hand into the folder: listed, but not trusted until the user says so.
    const QString manual = makeSourcePackage(packages.path(), "python-repl");
    registry.reload();
    QVariantMap p = providerOf(controller);
    REQUIRE_FALSE(p.isEmpty());
    CHECK_FALSE(p.value("available").toBool());
    CHECK(p.value("unavailableReason") == "Not trusted yet");
    CHECK_FALSE(controller.run("c", "1 + 1", kPythonFence));
    CHECK(lastText(controller.transcript("c"), "error").contains("Not trusted yet"));
    CHECK(SchemeReplController::liveSessionCount() == 0);

    // "Trust and enable".
    REQUIRE(registry.trustExtension(kPythonId));
    CHECK(providerOf(controller).value("available").toBool());
    CHECK(lastText(runCell(controller, "c", "x = 1\nx + 1"), "value") == "2");
    REQUIRE(SchemeReplController::liveSessionCount() == 1);

    // An edit of the adapter, noticed at the next scan: the live session ends, the provider says why.
    {
        QFile adapter(manual + "/adapter.py");
        REQUIRE(adapter.open(QIODevice::Append));
        adapter.write("\n# edited\n");
    }
    registry.reload();
    CHECK_FALSE(controller.hasSession("c"));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    p = providerOf(controller);
    CHECK_FALSE(p.value("available").toBool());
    CHECK(p.value("unavailableReason") == "Package changed since you trusted it");
    CHECK_FALSE(controller.run("c", "x", kPythonFence));
    CHECK(lastText(controller.transcript("c"), "error").contains("Package changed since you trusted it"));
    CHECK(SchemeReplController::liveSessionCount() == 0);

    // Reviewing and trusting again brings it back, with a fresh session.
    REQUIRE(registry.trustExtension(kPythonId));
    CHECK(lastText(runCell(controller, "c", "x"), "error").contains("NameError"));

    // A change nobody has scanned yet is still caught at launch (the files are hashed then).
    controller.stop("c");
    {
        QFile adapter(manual + "/adapter.py");
        REQUIRE(adapter.open(QIODevice::Append));
        adapter.write("\n# edited again\n");
    }
    CHECK_FALSE(controller.run("d", "1", kPythonFence));
    CHECK(lastText(controller.transcript("d"), "error").contains("Package changed since you trusted it"));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK_FALSE(controller.hasSession("c"));  // the older session ended with the change
}

TEST_CASE("Extension install: an update retires the running evaluation and drops its late reply",
          "[extension-install][external-repl]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    TrustEnv noOverride(false);
    QTemporaryDir packages;
    QTemporaryDir sources;
    zinc::ui::ExtensionRegistry registry(packages.path());
    SchemeReplController controller;
    controller.setRegistry(&registry);
    REQUIRE(installFrom(registry, makeSourcePackage(sources.path(), "v1")));

    // A cell is evaluating a long job when the package is replaced by a changed version.
    REQUIRE(controller.run("c", "import time\nprint('late')\ntime.sleep(30)\n'never'", kPythonFence));
    REQUIRE(QTest::qWaitFor([&] { return controller.isRunning("c") && controller.hasSession("c"); }, 5000));
    REQUIRE(installFrom(registry, makeSourcePackage(sources.path(), "v2", "\n# version 2\n")));
    CHECK(registry.interpreter(kPythonId, "python").isEmpty());

    CHECK_FALSE(controller.isRunning("c"));
    CHECK_FALSE(controller.hasSession("c"));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    const QVariantList after = controller.transcript("c");
    CHECK(lastText(after, "value").isEmpty());  // the reply never arrived
    CHECK(lastText(after, "notice").contains("changed, disabled or removed"));
    QTest::qWait(700);  // nothing arrives afterwards
    CHECK(controller.transcript("c") == after);
    CHECK(SchemeReplController::liveSessionCount() == 0);

    // The new version is trusted by the install, and the next run is a fresh session on it.
    CHECK(providerOf(controller).value("available").toBool());
    CHECK(lastText(runCell(controller, "c", "'ok'"), "value") == "'ok'");
}

TEST_CASE("Extension install: removing a package ends its sessions and forgets its trust",
          "[extension-install][external-repl]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    TrustEnv noOverride(false);
    QTemporaryDir packages;
    QTemporaryDir sources;
    zinc::ui::ExtensionRegistry registry(packages.path());
    SchemeReplController controller;
    controller.setRegistry(&registry);
    REQUIRE(installFrom(registry, makeSourcePackage(sources.path(), "src")));
    REQUIRE(registry.setInterpreter(kPythonId, "python", QStandardPaths::findExecutable("python3")));
    runCell(controller, "c", "x = 1");
    REQUIRE(SchemeReplController::liveSessionCount() == 1);
    CHECK(zinc::extensions::readTrustRecord(packages.path(), kPythonId, "python").size() == 64);

    REQUIRE(registry.removeExtension(kPythonId));
    CHECK_FALSE(QFileInfo::exists(packages.path() + "/" + kPythonId));
    CHECK(hiddenIn(packages.path()).isEmpty());
    CHECK(registry.extensions().isEmpty());
    CHECK(providerOf(controller).isEmpty());
    CHECK_FALSE(controller.hasSession("c"));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(zinc::extensions::readTrustRecord(packages.path(), kPythonId, "python").isEmpty());
    CHECK(zinc::extensions::readInterpreter(packages.path(), kPythonId, "python").isEmpty());

    // The cell keeps its fence but nothing runs it.
    CHECK_FALSE(controller.run("c", "x", kPythonFence));
    CHECK(lastText(controller.transcript("c"), "error").contains("No installed extension provides this language"));
    CHECK(SchemeReplController::liveSessionCount() == 0);

    // Installing it again needs no leftover state and trusts it anew.
    REQUIRE(installFrom(registry, makeSourcePackage(sources.path(), "src2")));
    CHECK(lastText(runCell(controller, "c", "x"), "error").contains("NameError"));
}

TEST_CASE("Extension install: recovery mode lists no packages and starts no adapter",
          "[extension-install][external-repl]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    TrustEnv noOverride(false);
    QTemporaryDir packages;
    QTemporaryDir sources;
    {
        zinc::ui::ExtensionRegistry normal(packages.path());
        REQUIRE(installFrom(normal, makeSourcePackage(sources.path(), "src")));
    }
    EnvVar recovery("ZINC_DISABLE_EXTENSIONS", "1");
    zinc::ui::ExtensionRegistry registry(packages.path());
    SchemeReplController controller;
    controller.setRegistry(&registry);
    CHECK(registry.extensions().isEmpty());
    CHECK(providerOf(controller).isEmpty());
    CHECK_FALSE(controller.run("c", "1", kPythonFence));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    // Installing is refused too, and leaves nothing behind.
    const QVariantMap refused = registry.prepareInstall(makeSourcePackage(sources.path(), "again"));
    CHECK_FALSE(refused.value("ok").toBool());
    CHECK(hiddenIn(packages.path()).isEmpty());
}

TEST_CASE("Extension install: a package that cannot be installed changes nothing",
          "[extension-install]") {
    QTemporaryDir packages;
    QTemporaryDir sources;
    zinc::ui::ExtensionRegistry registry(packages.path());

    QDir().mkpath(sources.path() + "/empty");
    QVariantMap result = registry.prepareInstall(sources.path() + "/empty");
    CHECK_FALSE(result.value("ok").toBool());
    CHECK(result.value("errorCode") == "invalid-package");
    CHECK_FALSE(result.value("error").toString().isEmpty());
    CHECK_FALSE(registry.installPending());

    result = registry.prepareInstall(sources.path() + "/missing");
    CHECK(result.value("errorCode") == "not-a-folder");
    CHECK(registry.confirmInstall().value("errorCode") == "nothing-staged");

#if defined(Q_OS_UNIX)
    const QString linked = makeSourcePackage(sources.path(), "linked");
    REQUIRE(QFile::link("/etc/hostname", linked + "/hostname"));
    result = registry.prepareInstall(linked);
    CHECK(result.value("errorCode") == "symlink");
#endif
    CHECK(hiddenIn(packages.path()).isEmpty());
    CHECK(registry.extensions().isEmpty());

    // A file URL from the folder dialog works like a path.
    result = registry.prepareInstall(QUrl::fromLocalFile(makeSourcePackage(sources.path(), "ok")).toString());
    CHECK(result.value("ok").toBool());
    registry.cancelInstall();
    CHECK(hiddenIn(packages.path()).isEmpty());
}

TEST_CASE("Extension install: leftovers of an interrupted install are cleaned when the registry starts",
          "[extension-install]") {
    QTemporaryDir packages;
    QTemporaryDir sources;
    {
        zinc::ui::ExtensionRegistry registry(packages.path());
        REQUIRE(installFrom(registry, makeSourcePackage(sources.path(), "src")));
    }
    const QString live = packages.path() + "/" + kPythonId;
    // A crash mid-copy, and one between moving the old version aside and switching.
    QDir().mkpath(packages.path() + "/.staging-half");
    QFile half(packages.path() + "/.staging-half/manifest.json");
    REQUIRE(half.open(QIODevice::WriteOnly));
    half.write("{ partial");
    half.close();
    REQUIRE(QDir().rename(live, packages.path() + "/.old-" + kPythonId + "~abc"));

    zinc::ui::ExtensionRegistry registry(packages.path());
    CHECK(hiddenIn(packages.path()).isEmpty());
    CHECK(QFileInfo::exists(live + "/manifest.json"));
    REQUIRE(registry.extensions().size() == 1);
    CHECK(registry.extensions().first().toMap().value("valid").toBool());
}

#if defined(Q_OS_UNIX)
TEST_CASE("Extension install: the user picks an interpreter; the choice is part of the trust",
          "[extension-install][external-repl]") {
    const QString python = QStandardPaths::findExecutable("python3");
    if (python.isEmpty()) SKIP("python3 is not on PATH");
    TrustEnv noOverride(false);
    QTemporaryDir packages;
    QTemporaryDir sources;
    QTemporaryDir tools;
    const QString wrapper = tools.path() + "/my-python";
    {
        QFile f(wrapper);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write(("#!/bin/sh\nexec " + python + " \"$@\"\n").toUtf8());
        f.close();
        QFile::setPermissions(wrapper, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    zinc::ui::ExtensionRegistry registry(packages.path());
    SchemeReplController controller;
    controller.setRegistry(&registry);

    // No Python on PATH: the package installs, the cell stays editable, and Run says what to do.
    {
        EnvVar noPath("PATH", "");
        const QVariantMap prepared = registry.prepareInstall(makeSourcePackage(sources.path(), "src"));
        REQUIRE(prepared.value("ok").toBool());
        const QVariantMap p = prepared.value("preview").toMap().value("providers").toList().value(0).toMap();
        CHECK(p.value("needsInterpreter").toBool());
        CHECK(p.value("interpreterFound").toString().isEmpty());
        const QVariantMap confirmed = registry.confirmInstall();
        REQUIRE(confirmed.value("ok").toBool());
        CHECK_FALSE(confirmed.value("trusted").toBool());  // nothing to trust until it can launch

        const QVariantMap listed = providerOf(controller);
        CHECK_FALSE(listed.value("available").toBool());
        CHECK(listed.value("unavailableReason").toString().contains("python3 was not found"));
        CHECK(listed.value("unavailableReason").toString().contains("Settings"));
        CHECK_FALSE(controller.run("c", "1", kPythonFence));
        CHECK(lastText(controller.transcript("c"), "error").contains("Choose an interpreter"));
        CHECK(SchemeReplController::liveSessionCount() == 0);
        CHECK_FALSE(registry.trustExtension(kPythonId));  // cannot trust what cannot launch

        // A file that is not an executable is refused; the chosen interpreter is.
        CHECK_FALSE(registry.setInterpreter(kPythonId, "python", tools.path() + "/missing"));
        CHECK_FALSE(registry.setInterpreter(kPythonId, "python", packages.path() + "/" + kPythonId + "/adapter.py"));
        CHECK_FALSE(registry.setInterpreter(kPythonId, "no-such-provider", wrapper));
        REQUIRE(registry.setInterpreter(kPythonId, "python", QUrl::fromLocalFile(wrapper).toString()));
        CHECK(registry.interpreter(kPythonId, "python") == wrapper);
        CHECK(providerOf(controller).value("unavailableReason") == "Not trusted yet");  // launch is new to the user
        REQUIRE(registry.trustExtension(kPythonId));
        CHECK(providerOf(controller).value("available").toBool());
        CHECK(lastText(runCell(controller, "c", "x = 1\nx + 1"), "value") == "2");
        CHECK(SchemeReplController::liveSessionCount() == 1);

        // Choosing nothing again goes back to PATH (empty here): the session ends.
        REQUIRE(registry.setInterpreter(kPythonId, "python", QString()));
        CHECK_FALSE(controller.hasSession("c"));
        CHECK(providerOf(controller).value("unavailableReason").toString().contains("was not found"));
    }

    // PATH is back: the same python3 as before, but the launch differs from the trusted one
    // (the chosen wrapper), so trust has to be given again.
    registry.reload();
    CHECK(providerOf(controller).value("unavailableReason") == "Package changed since you trusted it");
    REQUIRE(registry.trustExtension(kPythonId));
    CHECK(lastText(runCell(controller, "c", "1 + 1"), "value") == "2");

    // And a later change of PATH resolution invalidates it as well.
    {
        QTemporaryDir other;
        QFile::copy(wrapper, other.path() + "/python3");
        QFile::setPermissions(other.path() + "/python3",
                              QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        EnvVar path("PATH", (other.path() + ":" + qgetenv("PATH")).toUtf8());
        registry.reload();
        CHECK_FALSE(providerOf(controller).value("available").toBool());
        CHECK(providerOf(controller).value("unavailableReason") == "Package changed since you trusted it");
        CHECK_FALSE(controller.hasSession("c"));
    }
}
#endif

#endif  // install


namespace {

// A page tall enough to scroll, with a REPL cell "r" (Below) whose output overflows its pane.
struct OutputFixture {
    std::unique_ptr<QObject> host;
    QObject* editor = nullptr;
    QObject* cell = nullptr;
    QObject* pane = nullptr;
    QQuickItem* flick = nullptr;
    QQuickItem* page = nullptr;
    QQuickWindow* window = nullptr;
};

OutputFixture makeOutputFixture(QQmlEngine& engine) {
    OutputFixture f;
    f.host = createEditorHost(engine);
    f.editor = editorOf(f.host.get());
    for (int i = 0; i < 40; ++i)
        evalIn(f.editor, QStringLiteral("blocksModel.append({blockId: 'p%1', blockType: 'paragraph', content: 'line %1'})").arg(i));
    evalIn(f.editor, "setReplLayout('r', {placement: 'below', dockedPlacement: 'below'})");
    f.cell = blockControlAt(f.editor, 1);
    REQUIRE(f.cell);
    REQUIRE(QMetaObject::invokeMethod(f.cell, "loadLayout"));
    QVariantList entries;
    for (int i = 0; i < 80; ++i)
        entries.append(QVariantMap{{"kind", "output"}, {"text", QStringLiteral("row %1").arg(i)}});
    f.cell->setProperty("entries", entries);
    QTest::qWait(200);
    f.pane = f.cell->findChild<QObject*>(QStringLiteral("replDockedOutput"));
    REQUIRE(f.pane);
    f.flick = f.pane->property("flickable").value<QQuickItem*>();
    f.page = f.editor->findChild<QQuickItem*>(QStringLiteral("blockEditorFlickable"));
    REQUIRE(f.flick);
    REQUIRE(f.page);
    f.window = qobject_cast<QQuickWindow*>(f.host.get());
    return f;
}

void wheel(OutputFixture& f, int angle, QPointF at = QPointF(-1, -1)) {
    auto* paneItem = qobject_cast<QQuickItem*>(f.pane);
    const QPointF local = at.x() >= 0 ? at : paneItem->mapToScene(QPointF(20, 20));
    QWheelEvent ev(local, f.window->mapToGlobal(local), QPoint(), QPoint(0, angle), Qt::NoButton,
                   Qt::NoModifier, Qt::NoScrollPhase, false, Qt::MouseEventNotSynthesized);
    QCoreApplication::sendEvent(f.window, &ev);
    QTest::qWait(30);
}

QPoint paneCenter(OutputFixture& f) {
    auto* paneItem = qobject_cast<QQuickItem*>(f.pane);
    return paneItem->mapToScene(QPointF(30, 10)).toPoint();
}

}  // namespace

TEST_CASE("QML: REPL output wheel scrolls the output first, then the page",
          "[repl][blockeditor][output-pane]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto f = makeOutputFixture(engine);
    REQUIRE(f.flick->property("contentHeight").toReal() > f.flick->height() + 50);
    f.page->setProperty("contentY", 0.0);
    REQUIRE(f.page->property("contentHeight").toReal() > f.page->height() + 200);

    // Sanity: the page itself scrolls from the wheel away from the output.
    wheel(f, -120, QPointF(300, 650));
    REQUIRE(f.page->property("contentY").toReal() > 0.0);
    f.page->setProperty("contentY", 0.0);

    // Middle of the output: only the output moves.
    f.flick->setProperty("contentY", 60.0);
    const qreal pageY0 = f.page->property("contentY").toReal();
    wheel(f, -120);
    CHECK(f.flick->property("contentY").toReal() > 60.0);
    CHECK(f.page->property("contentY").toReal() == pageY0);

    // Bottom of the output scrolling down: the page moves, the output stays.
    const qreal maxY = f.flick->property("contentHeight").toReal() - f.flick->height();
    f.flick->setProperty("contentY", maxY);
    wheel(f, -120);
    CHECK(f.flick->property("contentY").toReal() == Catch::Approx(maxY));
    CHECK(f.page->property("contentY").toReal() > pageY0);

    // Top of the output scrolling up: the page moves back up.
    const qreal pageY1 = f.page->property("contentY").toReal();
    f.flick->setProperty("contentY", 0.0);
    wheel(f, 120);
    CHECK(f.flick->property("contentY").toReal() == 0.0);
    CHECK(f.page->property("contentY").toReal() < pageY1);
}

TEST_CASE("QML: REPL output context menu copies the selection and keeps it",
          "[repl][blockeditor][output-pane]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto f = makeOutputFixture(engine);
    auto* text = f.pane->property("textControl").value<QObject*>();
    auto* copy = f.pane->findChild<QObject*>(QStringLiteral("replOutputCopyItem"));
    REQUIRE(text);
    REQUIRE(copy);
    CHECK_FALSE(copy->property("enabled").toBool());

    QMetaObject::invokeMethod(text, "select", Q_ARG(int, 0), Q_ARG(int, 5));
    const QString selected = text->property("selectedText").toString();
    REQUIRE_FALSE(selected.isEmpty());
    CHECK(copy->property("enabled").toBool());

    QTest::mouseClick(f.window, Qt::RightButton, Qt::NoModifier, paneCenter(f));
    QTest::qWait(100);
    CHECK(text->property("selectedText").toString() == selected);
    auto* menu = f.pane->property("contextMenu").value<QObject*>();
    REQUIRE(menu);
    CHECK(menu->property("visible").toBool());

    QGuiApplication::clipboard()->clear();
    REQUIRE(QMetaObject::invokeMethod(copy, "triggered"));
    CHECK(QGuiApplication::clipboard()->text() == selected);
}

TEST_CASE("QML: REPL output takes keyboard focus; Tab returns to the input, Return adds a block",
          "[repl][blockeditor][output-pane]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto f = makeOutputFixture(engine);
    auto* text = f.pane->property("textControl").value<QObject*>();
    auto* input = f.cell->property("textControl").value<QObject*>();
    REQUIRE(text);
    REQUIRE(input);
    const int blocks = evalIn(f.editor, "blocksModel.count").toInt();

    QTest::mouseClick(f.window, Qt::LeftButton, Qt::NoModifier, paneCenter(f));
    QTest::qWait(50);
    CHECK(text->property("activeFocus").toBool());
    const int caret = text->property("cursorPosition").toInt();
    const int inputCaret = input->property("cursorPosition").toInt();
    const QString inputText = input->property("text").toString();

    // Arrows move the output's caret; Shift extends a selection; the input is untouched.
    QTest::keyClick(f.window, Qt::Key_Down);
    CHECK(text->property("cursorPosition").toInt() > caret);
    QTest::keyClick(f.window, Qt::Key_Right, Qt::ShiftModifier);
    CHECK_FALSE(text->property("selectedText").toString().isEmpty());
    QTest::keyClick(f.window, Qt::Key_End, Qt::ControlModifier);
    CHECK(text->property("cursorPosition").toInt() == text->property("length").toInt());
    CHECK(f.flick->property("contentY").toReal() > 0.0);
    QTest::keyClick(f.window, Qt::Key_PageUp);
    CHECK(text->property("cursorPosition").toInt() < text->property("length").toInt());
    QTest::keyClick(f.window, Qt::Key_Home, Qt::ControlModifier);
    CHECK(text->property("cursorPosition").toInt() == 0);
    CHECK(input->property("cursorPosition").toInt() == inputCaret);
    CHECK(input->property("text").toString() == inputText);
    CHECK(text->property("activeFocus").toBool());

    QTest::keyClick(f.window, Qt::Key_Tab);
    QTest::qWait(30);
    CHECK(input->property("activeFocus").toBool());
    CHECK_FALSE(text->property("activeFocus").toBool());

    QTest::mouseClick(f.window, Qt::LeftButton, Qt::NoModifier, paneCenter(f));
    QTest::qWait(50);
    REQUIRE(text->property("activeFocus").toBool());
    QTest::keyClick(f.window, Qt::Key_Return);
    QTest::qWait(300);
    CHECK(evalIn(f.editor, "blocksModel.count").toInt() == blocks + 1);
    CHECK(evalIn(f.editor, "blocksModel.get(2).blockType").toString() == "paragraph");
    CHECK(evalIn(f.editor, "blocksModel.get(2).blockId").toString() != "c");
    CHECK(evalIn(f.editor, "blocksModel.get(1).content").toString() == inputText);
}

TEST_CASE("QML: the REPL cell's Script menu saves and loads files", "[repl][repl-script][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);

    for (const char* name : {"replScriptButton", "replScriptMenu", "replScriptFileItem", "replSaveScriptItem",
                             "replSaveScriptAsItem", "replSaveScriptToFileItem", "replLoadScriptItem",
                             "replLoadScriptFromFileItem", "replDeleteScriptItem"}) {
        INFO(name);
        CHECK(cell->findChild<QObject*>(QString::fromLatin1(name)));
    }
    CHECK(cell->property("scriptPath").toString().isEmpty());

    const auto textOf = [&] {
        return cell->property("textControl").value<QObject*>()->property("text").toString();
    };
    const auto call = [&](const char* fn, const QString& arg) {
        QVariant ret;
        REQUIRE(QMetaObject::invokeMethod(cell, fn, Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, arg)));
        return ret.toBool();
    };
    const auto read = [](const QString& path) {
        QFile f(path);
        REQUIRE(f.open(QIODevice::ReadOnly));
        return QString::fromUtf8(f.readAll());
    };

    const QString one = dir.filePath("one.scm");
    {
        QFile f(one);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("(define loaded 42)\r\n(print loaded)");
    }
    const QString original = textOf();
    REQUIRE(call("loadScriptFrom", one));
    CHECK(textOf() == "(define loaded 42)\n(print loaded)");
    CHECK(QDir::fromNativeSeparators(cell->property("scriptPath").toString()) == one);
    CHECK(cell->findChild<QObject*>("replScriptError")->property("visible").toBool() == false);

    // The page content carries the text, not the path.
    const QString markdown = evalIn(editor, "blocksModel.serializeContentToMarkdown()").toString();
    CHECK(markdown.contains("```zinc-repl\n(define loaded 42)\n(print loaded)\n```"));
    CHECK_FALSE(markdown.contains(dir.path()));
    CHECK(evalIn(editor, "replLayoutFor('r').scriptTarget.path").toString().endsWith("one.scm"));
    CHECK(cell->findChild<QObject*>("replScriptFileItem")->property("text").toString() == "one.scm");

    // Undo restores the old text in one step.
    QMetaObject::invokeMethod(cell->property("textControl").value<QObject*>(), "undo");
    CHECK(textOf() == original);
    QMetaObject::invokeMethod(cell->property("textControl").value<QObject*>(), "redo");
    CHECK(textOf() == "(define loaded 42)\n(print loaded)");

    // Save Script writes the edited text back to the same file.
    cell->property("textControl").value<QObject*>()->setProperty("text", QStringLiteral("(edited)"));
    REQUIRE(QMetaObject::invokeMethod(cell, "saveScript"));
    CHECK(read(one) == "(edited)");

    // Save As another file switches the association.
    const QString two = dir.filePath("two.scm");
    REQUIRE(call("saveScriptTo", QUrl::fromLocalFile(two).toString()));
    CHECK(read(two) == "(edited)");
    CHECK(QDir::fromNativeSeparators(cell->property("scriptPath").toString()) == two);

    // A failed load shows an error and leaves the text and association alone.
    CHECK_FALSE(call("loadScriptFrom", dir.filePath("missing.scm")));
    CHECK(textOf() == "(edited)");
    CHECK(QDir::fromNativeSeparators(cell->property("scriptPath").toString()) == two);
    auto* error = cell->findChild<QObject*>("replScriptError");
    CHECK(error->property("visible").toBool());
    CHECK_FALSE(error->property("text").toString().isEmpty());
    REQUIRE(call("saveScriptTo", two));
    CHECK_FALSE(error->property("visible").toBool());
}

TEST_CASE("QML: Load Script is disabled in a read-only editor", "[repl][repl-script][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    editor->setProperty("readOnly", true);
    CHECK_FALSE(cell->findChild<QObject*>("replLoadScriptFromFileItem")->property("enabled").toBool());
    QTemporaryDir dir;
    QFile f(dir.filePath("a.scm"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("x");
    f.close();
    QVariant ret;
    REQUIRE(QMetaObject::invokeMethod(cell, "loadScriptFrom", Q_RETURN_ARG(QVariant, ret),
                                      Q_ARG(QVariant, f.fileName())));
    CHECK_FALSE(ret.toBool());
}

TEST_CASE("QML: the Script menu lists its items in order", "[repl][repl-script][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    auto* menu = cell->findChild<QObject*>("replScriptMenu");
    REQUIRE(menu);
    QStringList names;
    for (int i = 0; i < menu->property("count").toInt(); ++i) {
        QQuickItem* item = nullptr;
        REQUIRE(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, i)));
        REQUIRE(item);
        names << (item->objectName().isEmpty() ? QStringLiteral("-") : item->objectName());
    }
    CHECK(names == QStringList{"replScriptFileItem", "replSaveScriptItem", "replSaveScriptAsItem",
                               "replSaveScriptToFileItem", "-", "replLoadScriptItem",
                               "replLoadScriptFromFileItem", "-", "replDeleteScriptItem"});
    CHECK(cell->findChild<QObject*>("replScriptFileItem")->property("text").toString() == "Not saved");
}

TEST_CASE("QML: the Script menu saves, loads and deletes database scripts", "[repl][repl-script][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine);
    auto* editor = editorOf(host.get());
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->resetDatabase());
    auto* cell = blockControlAt(editor, 1);
    REQUIRE(cell);
    auto* input = cell->property("textControl").value<QObject*>();
    const auto textOf = [&] { return input->property("text").toString(); };
    const auto callMap = [&](const char* fn, const QVariantList& args) {
        QVariant ret;
        bool ok = false;
        if (args.size() == 1) {
            ok = QMetaObject::invokeMethod(cell, fn, Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, args[0]));
        } else if (args.size() == 2) {
            ok = QMetaObject::invokeMethod(cell, fn, Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, args[0]),
                                           Q_ARG(QVariant, args[1]));
        }
        REQUIRE(ok);
        return ret;
    };
    const auto targetKind = [&] { return cell->property("scriptTargetKind").toString(); };

    // Save Script with no target asks for a name.
    CHECK(targetKind().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(cell, "saveScript"));
    QTest::qWait(50);
    auto* nameDialog = cell->findChild<QObject*>("replScriptNameDialog");
    REQUIRE(nameDialog);
    CHECK(nameDialog->property("visible").toBool());
    CHECK(cell->findChild<QObject*>("replScriptNameField"));
    QMetaObject::invokeMethod(nameDialog, "close");

    // Save As a name: a page in the Scripts notebook, and the cell's target.
    const auto first = callMap("saveScriptToDatabase", {"My Script", ""}).toMap();
    REQUIRE(first.value("ok").toBool());
    const auto pageId = first.value("pageId").toString();
    CHECK(targetKind() == "database");
    CHECK(cell->findChild<QObject*>("replScriptFileItem")->property("text").toString() == "My Script");
    CHECK(store->getPage(pageId).value("contentMarkdown").toString() == "```zinc-repl\n(define radius 3)\n```\n");

    // Edit, then Save Script updates the same page, with no duplicate.
    input->setProperty("text", QStringLiteral("(define radius 4)"));
    REQUIRE(QMetaObject::invokeMethod(cell, "saveScript"));
    CHECK(store->getPage(pageId).value("contentMarkdown").toString() == "```zinc-repl\n(define radius 4)\n```\n");
    CHECK(store->getPagesForNotebook(store->getPage(pageId).value("notebookId").toString()).size() == 1);

    // The target never reaches the page Markdown.
    const QString markdown = evalIn(editor, "blocksModel.serializeContentToMarkdown()").toString();
    CHECK_FALSE(markdown.contains("My Script"));
    CHECK_FALSE(markdown.contains(pageId));
    CHECK(evalIn(editor, "replLayoutFor('r').scriptTarget.pageId").toString() == pageId);

    // A name in use is reported, not overwritten, until the caller passes the page to replace.
    input->setProperty("text", QStringLiteral("(other)"));
    const auto clash = callMap("saveScriptToDatabase", {"my script", ""}).toMap();
    CHECK(clash.value("exists").toBool());
    CHECK(store->getPage(pageId).value("contentMarkdown").toString().contains("radius 4"));
    CHECK(callMap("saveScriptToDatabase", {"my script", pageId}).toMap().value("ok").toBool());
    CHECK(store->getPage(pageId).value("contentMarkdown").toString().contains("(other)"));

    // Load Script replaces the text in one undo step and makes the script the target.
    const auto second = callMap("saveScriptToDatabase", {"Second", ""}).toMap();
    REQUIRE(second.value("ok").toBool());
    input->setProperty("text", QStringLiteral("(draft)"));
    REQUIRE(callMap("loadScriptFromDatabase", {pageId}).toBool());
    CHECK(textOf() == "(other)");
    CHECK(cell->property("scriptTarget").toMap().value("pageId").toString() == pageId);
    QMetaObject::invokeMethod(input, "undo");
    CHECK(textOf() == "(draft)");
    QMetaObject::invokeMethod(input, "redo");
    CHECK(textOf() == "(other)");

    // The picker lists the scripts.
    REQUIRE(QMetaObject::invokeMethod(cell, "loadScript"));
    QTest::qWait(50);
    auto* picker = cell->findChild<QObject*>("replScriptPickerDialog");
    REQUIRE(picker);
    CHECK(picker->property("scripts").toList().size() == 2);
    QMetaObject::invokeMethod(picker, "close");

    // Delete Script clears the target when it was this cell's script and moves the page to the trash.
    REQUIRE(callMap("deleteDatabaseScript", {pageId}).toBool());
    CHECK(targetKind().isEmpty());
    CHECK(store->getPage(pageId).isEmpty());

    // Save Script with a vanished script asks for a name instead.
    REQUIRE(callMap("loadScriptFromDatabase", {second.value("pageId")}).toBool());
    store->deletePage(second.value("pageId").toString());
    REQUIRE(QMetaObject::invokeMethod(cell, "saveScript"));
    QTest::qWait(50);
    CHECK(targetKind().isEmpty());
    CHECK(cell->findChild<QObject*>("replScriptNameDialog")->property("visible").toBool());
}
