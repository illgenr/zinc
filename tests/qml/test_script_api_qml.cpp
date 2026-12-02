// Milestone 3 of plan/application-api.md: a Gambit REPL cell calls the application API.
// A cell runs a deterministic local process (the same code shape as the SSH example in
// docs/application-api.md, extracted from that file and pointed at a script instead of ssh),
// captures its output into a string and inserts it as a code block right after itself through
// zinc-call. The editors are real BlockEditors on a real DataStore; no ssh and no network.
#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <chrono>
#include <memory>

#include "application/ExecutionContext.hpp"
#include "ui/DataStore.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/SchemeReplController.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/ScriptApi.hpp"
#include "ui/qml_types.hpp"

#if defined(ZINC_EXTENSION_GAMBIT_HOST_PATH) && defined(ZINC_EXTENSION_HOST_PATH)

namespace Catch {
template <>
struct StringMaker<QString> {
    static std::string convert(const QString& value) { return "\"" + value.toStdString() + "\""; }
};
}  // namespace Catch

namespace {

struct EnvVar {
    EnvVar(const char* name, const QByteArray& value)
        : name_(name), had_(qEnvironmentVariableIsSet(name)), previous_(qgetenv(name)) {
        qputenv(name, value);
    }
    ~EnvVar() {
        if (had_) qputenv(name_, previous_);
        else qunsetenv(name_);
    }
    const char* name_;
    bool had_;
    QByteArray previous_;
};

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 20000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        QTest::qWait(10);
    }
    return predicate();
}

QVariant evalIn(QObject* scope, const QString& expression) {
    QQmlExpression expr(QQmlEngine::contextForObject(scope), scope, expression);
    const QVariant value = expr.evaluate();
    INFO(expression.toStdString() << " -> " << expr.error().toString().toStdString());
    REQUIRE_FALSE(expr.hasError());
    return value;
}

// The Scheme of the SSH example in docs/application-api.md, with its command lines replaced.
QString exampleSource(const QString& program, const QStringList& arguments) {
    QFile file(QStringLiteral(ZINC_SOURCE_DIR_PATH "/docs/application-api.md"));
    REQUIRE(file.open(QIODevice::ReadOnly));
    const QString doc = QString::fromUtf8(file.readAll());
    const int marker = doc.indexOf(QStringLiteral("<!-- example:capture-command -->"));
    REQUIRE(marker >= 0);
    const int open = doc.indexOf(QStringLiteral("```scheme\n"), marker);
    REQUIRE(open >= 0);
    const int start = open + 10;
    const int close = doc.indexOf(QStringLiteral("\n```"), start);
    REQUIRE(close > start);
    QString source = doc.mid(start, close - start);
    const QString begin = QStringLiteral(";; BEGIN command");
    const QString end = QStringLiteral(";; END command");
    const int b = source.indexOf(begin);
    const int e = source.indexOf(end);
    REQUIRE((b >= 0 && e > b));
    QStringList quoted;
    for (const QString& a : arguments) {
        quoted << QStringLiteral("\"") + QString(a).replace('\\', "\\\\").replace('"', "\\\"") + QStringLiteral("\"");
    }
    const QString replacement = QStringLiteral(";; BEGIN command\n(define program \"%1\")\n(define arguments '(%2))\n")
                                    .arg(program, quoted.join(' '));
    return source.left(b) + replacement + source.mid(e);
}

struct Script {
    QTemporaryDir dir;
    QString path;
    QString gate;
    // stdout, then stderr, with pauses so the merged order is deterministic; exits with `exitCode`.
    explicit Script(int exitCode, bool gated = false, double pause = 0.15) {
        path = dir.filePath("emit.sh");
        gate = dir.filePath("go");
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(QStringLiteral("#!/bin/sh\n").toUtf8());
        if (gated) {
            file.write(QStringLiteral("while [ ! -e '%1' ]; do sleep 0.02; done\n").arg(gate).toUtf8());
        }
        file.write(QStringLiteral("printf 'héllo ✓ \U0001F600\\n'\nsleep %1\nprintf 'to stderr\\n' >&2\nsleep %1\n"
                                  "printf 'last line, no newline'\nexit %2\n")
                       .arg(pause)
                       .arg(exitCode)
                       .toUtf8());
        file.close();
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    void open() const { QFile f(gate); REQUIRE(f.open(QIODevice::WriteOnly)); }
    static QString expected() {
        return QString::fromUtf8("héllo ✓ \U0001F600\nto stderr\nlast line, no newline");
    }
};

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QObject* a = nullptr;  // tab1, page p1: the cell's editor
    QObject* b = nullptr;  // tab2, page p2: another tab's editor
    zinc::ui::DataStore* store = nullptr;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    bool workspaceSwitched = false;
    QString cellId;

    // Sessions and transcripts live in a process-wide store keyed by tab, page and block ID, so
    // a test must not inherit the previous one's.
    ~Host() {
        zinc::ui::ScriptApi::setContextProvider({});
        if (a) {
            if (auto* c = a->property("replController").value<QObject*>()) {
                QMetaObject::invokeMethod(c, "releaseAll");
            }
        }
    }

    QObject* model(QObject* editor) const { return editor->property("blocksModel").value<QObject*>(); }
    int count(QObject* editor) const { return model(editor)->property("count").toInt(); }
    QString content(QObject* editor, int row) const {
        QVariantMap map;
        QMetaObject::invokeMethod(model(editor), "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
        return map.value("content").toString();
    }
    QString type(QObject* editor, int row) const {
        QVariantMap map;
        QMetaObject::invokeMethod(model(editor), "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
        return map.value("blockType").toString();
    }
    int undoIndex(QObject* editor) const {
        int out = -1;
        QMetaObject::invokeMethod(model(editor), "undoIndex", Q_RETURN_ARG(int, out));
        return out;
    }
    bool dirty(QObject* editor) const { return editor->property("dirty").toBool(); }
    QString stored(const QString& id) const { return store->getPageContentMarkdown(id); }
    QQuickWindow* window() const { return qobject_cast<QQuickWindow*>(root.get()); }
    QObject* controller() const { return a->property("replController").value<QObject*>(); }
    bool running() const { return controller()->property("running").toBool(); }
    QVariantList transcript() {
        QVariantList out;
        QMetaObject::invokeMethod(controller(), "transcript", Q_RETURN_ARG(QVariantList, out), Q_ARG(QString, cellId));
        return out;
    }
    bool cellRunning() {
        bool out = false;
        QMetaObject::invokeMethod(controller(), "isRunning", Q_RETURN_ARG(bool, out), Q_ARG(QString, cellId));
        return out;
    }
    QString lastOf(const QString& kind) {
        const auto t = transcript();
        for (auto it = t.crbegin(); it != t.crend(); ++it) {
            if (it->toMap().value("kind").toString() == kind) return it->toMap().value("text").toString();
        }
        return {};
    }
    QObject* cellControl() const {
        return evalIn(a, QStringLiteral("blockItemAt(1).blockControl")).value<QObject*>();
    }
    bool runCell() { return QMetaObject::invokeMethod(cellControl(), "runInput"); }
};

std::unique_ptr<Host> makeHost(const QString& cellSource, const QString& language = QStringLiteral("zinc-repl-gambit")) {
    zinc::ui::registerQmlTypes();
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 700; height: 700; visible: true\n"
        "    property alias a: edA\n"
        "    property alias b: edB\n"
        "    function seed(md1, md2) {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.applyPageUpdates([\n"
        "          { pageId: 'p1', title: 'One', parentId: '', depth: 0, sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: md1 },\n"
        "          { pageId: 'p2', title: 'Two', parentId: '', depth: 0, sortOrder: 1, updatedAt: '2026-01-01 00:00:00', contentMarkdown: md2 }])\n"
        "        return true\n"
        "    }\n"
        "    BlockEditor { id: edA; cursorTabId: 'tab1'; anchors.fill: parent }\n"
        "    BlockEditor { id: edB; cursorTabId: 'tab2'; anchors.fill: parent; visible: false; enabled: false }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ScriptApiHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->a = host->root->property("a").value<QObject*>();
    host->b = host->root->property("b").value<QObject*>();
    host->store = zinc::ui::DataStore::create(&host->engine, nullptr);
    host->services = std::make_unique<zinc::ui::DataStoreServices>(*host->store, &zinc::ui::LiveDocumentRegistry::instance());
    Host* h = host.get();
    zinc::ui::ScriptApi::setContextProvider([h] {
        if (h->workspaceSwitched) {
            return zinc::ui::unavailableContext(QStringLiteral("switched"), QStringLiteral("Workspace switched"));
        }
        return h->services->context(false);
    });
    qobject_cast<QQuickWindow*>(host->root.get())->show();
    const QString md1 = "before\n\n```" + language + "\n" + cellSource + "\n```\n\nafter";
    QMetaObject::invokeMethod(host->root.get(), "seed", Q_ARG(QVariant, md1), Q_ARG(QVariant, "other page\n\nsecond"));
    QMetaObject::invokeMethod(host->a, "loadPage", Q_ARG(QVariant, "p1"));
    QMetaObject::invokeMethod(host->b, "loadPage", Q_ARG(QVariant, "p2"));
    REQUIRE(waitUntil([&] { return host->count(host->a) == 3 && host->count(host->b) == 2; }, 5000));
    host->cellId = evalIn(host->a, "blocksModel.get(1).blockId").toString();
    QMetaObject::invokeMethod(host->controller(), "release", Q_ARG(QString, host->cellId));
    return host;
}

struct ProviderReset {
    ~ProviderReset() { zinc::ui::ScriptApi::setContextProvider({}); }
};

// What switching tabs does to the editors (EditorTabCache): the old one hidden and disabled, the new one shown.
void switchTabs(Host& h) {
    h.a->setProperty("visible", false);
    h.a->setProperty("enabled", false);
    h.b->setProperty("visible", true);
    h.b->setProperty("enabled", true);
}

}  // namespace

TEST_CASE("Script API: a Gambit cell inserts a process's output after itself, across a tab switch",
          "[qml][script-api][repl]") {
    EnvVar gambit("ZINC_EXTENSION_HOST_GAMBIT", ZINC_EXTENSION_GAMBIT_HOST_PATH);
    EnvVar noInit("ZINC_GAMBIT_NO_INIT", "1");
    ProviderReset reset;
    Script script(0, false, 0.25);
    auto h = makeHost(exampleSource(script.path, {}));
    const auto bMarkdownBefore = h->store->getPageContentMarkdown("p2");
    const int bCountBefore = h->count(h->b);
    const int bUndoBefore = h->undoIndex(h->b);
    const int undoBefore = h->undoIndex(h->a);

    REQUIRE(h->runCell());
    REQUIRE(waitUntil([&] { return h->cellRunning(); }, 5000));
    switchTabs(*h);  // the command is still running (about half a second)
    QTest::qWait(50);
    auto* focusAfterSwitch = h->window()->activeFocusItem();
    REQUIRE(h->cellRunning());
    REQUIRE(waitUntil([&] { return !h->cellRunning(); }));

    INFO("transcript error: " << h->lastOf("error").toStdString());
    CHECK(h->lastOf("error").isEmpty());
    CHECK(h->lastOf("value") == "\"accepted\"");  // the call's durability: accepted in the editor, not yet saved
    // The block is right after the cell, exact text, normal code block with no language.
    REQUIRE(h->count(h->a) == 4);
    CHECK(h->type(h->a, 1) == "code");
    CHECK(h->type(h->a, 2) == "code");
    CHECK(h->content(h->a, 2) == Script::expected());
    CHECK(h->content(h->a, 3) == "after");
    // The destination and the other tab are untouched: no focus moved, nothing written to page two.
    CHECK(h->count(h->b) == bCountBefore);
    CHECK(h->undoIndex(h->b) == bUndoBefore);
    CHECK_FALSE(h->dirty(h->b));
    CHECK(h->store->getPageContentMarkdown("p2") == bMarkdownBefore);
    CHECK(h->window()->activeFocusItem() == focusAfterSwitch);  // the insertion moved no focus
    CHECK_FALSE(h->a->property("activeFocus").toBool());
    CHECK(h->a->property("visible").toBool() == false);  // still the background tab

    // One Undo removes the insertion, Redo restores it.
    CHECK(h->undoIndex(h->a) == undoBefore + 1);
    QMetaObject::invokeMethod(h->model(h->a), "undo");
    CHECK(h->count(h->a) == 3);
    QMetaObject::invokeMethod(h->model(h->a), "redo");
    REQUIRE(h->count(h->a) == 4);
    CHECK(h->content(h->a, 2) == Script::expected());

    // Autosave persists it; reopening shows the same block.
    REQUIRE(waitUntil([&] { return !h->dirty(h->a); }, 6000));
    zinc::ui::MarkdownBlocks codec;
    const auto blocks = codec.parse(h->stored("p1"));
    REQUIRE(blocks.size() == 4);
    CHECK(blocks.at(1).toMap().value("language").toString() == "zinc-repl-gambit");
    CHECK(blocks.at(2).toMap().value("blockType").toString() == "code");
    CHECK(blocks.at(2).toMap().value("content").toString() == Script::expected());
    CHECK(blocks.at(2).toMap().value("language").toString().isEmpty());
    QMetaObject::invokeMethod(h->a, "loadPage", Q_ARG(QVariant, "p1"));
    REQUIRE(waitUntil([&] { return h->count(h->a) == 4; }, 5000));
    CHECK(h->content(h->a, 2) == Script::expected());
}

TEST_CASE("Script API: a failing command still inserts its output, then the cell reports the failure",
          "[qml][script-api][repl]") {
    EnvVar gambit("ZINC_EXTENSION_HOST_GAMBIT", ZINC_EXTENSION_GAMBIT_HOST_PATH);
    EnvVar noInit("ZINC_GAMBIT_NO_INIT", "1");
    ProviderReset reset;
    Script script(3);
    auto h = makeHost(exampleSource(script.path, {}));
    REQUIRE(h->runCell());
    REQUIRE(waitUntil([&] { return !h->cellRunning() && !h->transcript().isEmpty(); }));
    REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
    // The insertion committed before the cell raised; each call is committed on its own.
    REQUIRE(h->count(h->a) == 4);
    CHECK(h->content(h->a, 2) == Script::expected());
    CHECK(h->lastOf("error").contains("the command did not succeed"));
    CHECK(h->lastOf("error").contains("3"));
    INFO("value: " << h->lastOf("value").toStdString());
    CHECK(h->lastOf("value").isEmpty());
}

TEST_CASE("Script API: an origin that expired is refused with stale-target and nothing is inserted",
          "[qml][script-api][repl]") {
    EnvVar gambit("ZINC_EXTENSION_HOST_GAMBIT", ZINC_EXTENSION_GAMBIT_HOST_PATH);
    EnvVar noInit("ZINC_GAMBIT_NO_INIT", "1");
    ProviderReset reset;

    SECTION("a full reload of the page expires the cell's handle") {
        Script script(0, true, 0.01);
        auto h = makeHost(exampleSource(script.path, {}));
        const QString markdown = evalIn(h->a, "blocksModel.serializeContentToMarkdown()").toString();
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return h->cellRunning(); }, 5000));
        bool ok = false;
        QMetaObject::invokeMethod(h->model(h->a), "loadFromMarkdown", Q_RETURN_ARG(bool, ok), Q_ARG(QString, markdown));
        REQUIRE(ok);
        QTest::qWait(100);
        // The page reloaded under the running cell (every block has a new ID, the session follows).
        h->cellId = evalIn(h->a, "blocksModel.get(1).blockId").toString();
        script.open();
        REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
        CHECK(h->lastOf("error").contains("stale-target"));
        CHECK(h->count(h->a) == 3);
    }
    SECTION("a workspace switch stales the origin") {
        Script script(0, true, 0.01);
        auto h = makeHost(exampleSource(script.path, {}));
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return h->cellRunning(); }, 5000));
        h->workspaceSwitched = true;
        script.open();
        REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
        CHECK(h->lastOf("error").contains("stale-target"));
        CHECK(h->count(h->a) == 3);
        CHECK(h->count(h->b) == 2);
    }
    SECTION("Stop ends the evaluation and nothing is inserted afterwards") {
        Script script(0, true, 0.01);
        auto h = makeHost(exampleSource(script.path, {}));
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return h->cellRunning(); }, 5000));
        QMetaObject::invokeMethod(h->controller(), "stop", Q_ARG(QString, h->cellId));
        REQUIRE(waitUntil([&] { return !h->cellRunning(); }, 5000));
        script.open();
        QTest::qWait(500);
        CHECK(h->count(h->a) == 3);
        CHECK(h->lastOf("error") == "Stopped.");
    }
    SECTION("deleting the cell while it runs inserts nothing, here or on another page") {
        Script script(0, true, 0.01);
        auto h = makeHost(exampleSource(script.path, {}));
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return h->cellRunning(); }, 5000));
        QMetaObject::invokeMethod(h->model(h->a), "remove", Q_ARG(int, 1));
        script.open();
        QTest::qWait(1500);
        CHECK(h->count(h->a) == 2);  // "before", "after"
        CHECK(h->count(h->b) == 2);
        for (int i = 0; i < h->count(h->a); ++i) CHECK(h->type(h->a, i) == "paragraph");
        CHECK(h->content(h->b, 0) == "other page");
    }
}

TEST_CASE("Script API: cells of other runtimes and a missing service get structured errors",
          "[qml][script-api][repl]") {
    EnvVar gambit("ZINC_EXTENSION_HOST_GAMBIT", ZINC_EXTENSION_GAMBIT_HOST_PATH);
    EnvVar biwa("ZINC_EXTENSION_HOST", ZINC_EXTENSION_HOST_PATH);
    EnvVar noInit("ZINC_GAMBIT_NO_INIT", "1");
    ProviderReset reset;
    const QString call = "(zinc-call \"api.describe\" '())";

    SECTION("a Biwa cell when the process has no service") {
        auto h = makeHost(call, "zinc-repl");
        zinc::ui::ScriptApi::setContextProvider({});
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
        CHECK(h->lastOf("error").contains("permission-denied"));
    }
    SECTION("a Gambit cell when the process has no service") {
        auto h = makeHost(call);
        zinc::ui::ScriptApi::setContextProvider({});
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
        CHECK(h->lastOf("error").contains("permission-denied"));
    }
    SECTION("a Gambit cell reads through the API but cannot create pages") {
        auto h = makeHost(
            "(define tree (zinc-call \"tree.get\" '()))\n"
            "(define created (with-exception-catcher\n"
            "  (lambda (e) (zinc-api-error-code e))\n"
            "  (lambda () (zinc-call \"pages.create\" '((\"title\" . \"x\"))))))\n"
            "(list (pair? tree) created (cdr (assoc \"pageId\" (zinc-context))))");
        REQUIRE(h->runCell());
        REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
        INFO("error: " << h->lastOf("error").toStdString());
        CHECK(h->lastOf("error").isEmpty());
        CHECK(h->lastOf("value") == "(#t \"permission-denied\" \"p1\")");
    }
}

TEST_CASE("Script API: a Biwa cell reads context/pages, inserts blocks with undo/redo/persistence, and cannot create pages",
          "[qml][script-api][repl][biwa]") {
    EnvVar biwa("ZINC_EXTENSION_HOST", ZINC_EXTENSION_HOST_PATH);
    ProviderReset reset;

    const QString source = QStringLiteral(
        "(define ctx (zinc-context))\n"
        "(define page-id (cdr (assoc \"pageId\" ctx)))\n"
        "(define page (zinc-call \"pages.get\" (list (cons \"pageId\" page-id))))\n"
        "(define title (cdr (assoc \"title\" (cdr (assoc \"page\" page)))))\n"
        "(define created (with-exception-catcher\n"
        "  (lambda (e) (zinc-api-error-code e))\n"
        "  (lambda () (zinc-call \"pages.create\" '((\"title\" . \"x\"))))))\n"
        "(define inserted (zinc-call \"blocks.insert\"\n"
        "  (list (cons \"position\" \"after\")\n"
        "        (cons \"target\" (list (cons \"kind\" \"origin\")))\n"
        "        (cons \"blocks\" (vector (list (cons \"type\" \"code\")\n"
        "                                     (cons \"text\" \"from biwa\\nline 2\")\n"
        "                                     (cons \"language\" \"\")))))))\n"
        "(list page-id title created (cdr (assoc \"durability\" inserted)))");
    auto h = makeHost(source, "zinc-repl");
    const int undoBefore = h->undoIndex(h->a);

    REQUIRE(h->runCell());
    REQUIRE(waitUntil([&] { return !h->cellRunning(); }));
    INFO("error: " << h->lastOf("error").toStdString());
    CHECK(h->lastOf("error").isEmpty());
    CHECK(h->lastOf("value") == "(\"p1\" \"One\" \"permission-denied\" \"accepted\")");

    // Inserted code block sits right after the Biwa cell.
    REQUIRE(h->count(h->a) == 4);
    CHECK(h->type(h->a, 1) == "code");
    CHECK(h->type(h->a, 2) == "code");
    CHECK(h->content(h->a, 2) == "from biwa\nline 2");
    CHECK(h->content(h->a, 3) == "after");

    // One Undo removes the insertion, Redo restores it.
    CHECK(h->undoIndex(h->a) == undoBefore + 1);
    QMetaObject::invokeMethod(h->model(h->a), "undo");
    CHECK(h->count(h->a) == 3);
    QMetaObject::invokeMethod(h->model(h->a), "redo");
    REQUIRE(h->count(h->a) == 4);
    CHECK(h->content(h->a, 2) == "from biwa\nline 2");

    // Autosave persists it; reopening shows the same block.
    REQUIRE(waitUntil([&] { return !h->dirty(h->a); }, 6000));
    zinc::ui::MarkdownBlocks codec;
    const auto blocks = codec.parse(h->stored("p1"));
    REQUIRE(blocks.size() == 4);
    CHECK(blocks.at(1).toMap().value("language").toString() == "zinc-repl");
    CHECK(blocks.at(2).toMap().value("blockType").toString() == "code");
    CHECK(blocks.at(2).toMap().value("content").toString() == "from biwa\nline 2");
    CHECK(blocks.at(2).toMap().value("language").toString().isEmpty());
    QMetaObject::invokeMethod(h->a, "loadPage", Q_ARG(QVariant, "p1"));
    REQUIRE(waitUntil([&] { return h->count(h->a) == 4; }, 5000));
    CHECK(h->content(h->a, 2) == "from biwa\nline 2");
}

#endif
