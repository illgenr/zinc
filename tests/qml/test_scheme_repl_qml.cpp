// Scheme REPL cells in the block editor (plan/scheme-repl.md).

#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <array>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>
#include <QWindow>

#include <memory>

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
                                          const QString& pageId = {}) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    const QString tabInit = tabId.isEmpty() ? QString()
        : QStringLiteral("cursorTabId: \"%1\"; pageId: \"%2\";").arg(tabId, pageId);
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
    CHECK_FALSE(typesFor("repl").contains("repl"));
    menu->setProperty("replAvailable", true);
    for (const QString& filter : {QStringLiteral("repl"), QStringLiteral("REPL"), QStringLiteral("scheme"),
                                  QStringLiteral("lisp")}) {
        INFO(filter.toStdString());
        const QStringList types = typesFor(filter);
        REQUIRE_FALSE(types.isEmpty());
        CHECK(types.first() == "repl");
        CHECK_FALSE(types.contains("replGambit"));
    }
    menu->setProperty("gambitReplAvailable", true);
    CHECK(typesFor("gambit") == QStringList{"replGambit"});
    CHECK(typesFor("repl").mid(0, 2) == QStringList{"repl", "replGambit"});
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
    CHECK(slashMenu->property("replAvailable").toBool());

    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    slashMenu->setProperty("currentBlockIndex", 0);
    QVariantMap command{{"type", "repl"}, {"label", "Scheme REPL"}};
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
    CHECK_FALSE(slashMenu->property("replAvailable").toBool());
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
    CHECK_FALSE(slashMenu->property("gambitReplAvailable").toBool());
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
    CHECK(slashMenu->property("gambitReplAvailable").toBool());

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
