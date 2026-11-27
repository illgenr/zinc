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
#include <QSignalSpy>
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

QVariant evalIn(QObject* scope, const QString& expression) {
    QQmlExpression expr(QQmlEngine::contextForObject(scope), scope, expression);
    const QVariant value = expr.evaluate();
    INFO(expression.toStdString() << " -> " << expr.error().toString().toStdString());
    REQUIRE_FALSE(expr.hasError());
    return value;
}

// An editor showing paragraph "a", REPL cell "r" and paragraph "c".
std::unique_ptr<QObject> createEditorHost(QQmlEngine& engine) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData(R"qml(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 700; visible: true
            property alias editor: editor
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({blockId: "a", blockType: "paragraph", content: ""})
                editor.blocksModel.append({blockId: "r", blockType: "code", language: "zinc-repl",
                                           content: "(define radius 3)"})
                editor.blocksModel.append({blockId: "c", blockType: "paragraph", content: "After"})
            }
        }
    )qml", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SchemeReplEditorHost.qml")));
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
    }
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
