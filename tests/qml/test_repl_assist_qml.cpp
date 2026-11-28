// Completion, hover and colouring in REPL cells (plan/language-providers.md, milestone 4):
// the controller's assist API, then the editor.

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QVariantMap>

#include <memory>

#include "extensions/EditorAssist.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/SchemeReplController.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::SchemeReplController;
namespace ex = zinc::extensions;

#if defined(ZINC_EXTENSION_HOST_PATH)

namespace {

QStringList labelsOf(const QVariantList& items) {
    QStringList out;
    for (const QVariant& i : items) out << i.toMap().value("label").toString();
    return out;
}

QVariantMap itemNamed(const QVariantList& items, const QString& label) {
    for (const QVariant& i : items) {
        if (i.toMap().value("label") == label) return i.toMap();
    }
    return {};
}

void useHelpers(SchemeReplController& controller) {
    controller.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
#if defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)
    controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
#endif
    REQUIRE(controller.available());
}

bool runAndWait(SchemeReplController& controller, const QString& cell, const QString& source,
                const QString& fence = QStringLiteral("zinc-repl")) {
    if (!controller.run(cell, source, fence)) return false;
    return QTest::qWaitFor([&] { return !controller.isRunning(cell); }, 20000);
}

// Waits for the last answer of a query (pending false) and returns the merged items.
struct Answer {
    QVariantList items;
    bool pending = true;
    bool arrived = false;
};

Answer completeAndWait(SchemeReplController& controller, const QString& cell, const QString& fence,
                       const QString& text, int cursor, qint64 revision, bool explicitRequest = false) {
    Answer answer;
    QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);
    const QVariantMap first = controller.requestCompletions(cell, fence, text, cursor, revision, explicitRequest);
    REQUIRE_FALSE(first.isEmpty());
    answer.items = first.value("items").toList();
    answer.pending = first.value("pending").toBool();
    const qint64 ticket = first.value("ticket").toLongLong();
    if (answer.pending) {
        QTest::qWaitFor([&] {
            for (const auto& args : spy) {
                if (args.at(1).toLongLong() == ticket && !args.at(3).toBool()) return true;
            }
            return false;
        }, 10000);
        for (const auto& args : spy) {
            if (args.at(1).toLongLong() == ticket) {
                answer.items = args.at(2).toList();
                answer.pending = args.at(3).toBool();
                answer.arrived = true;
            }
        }
    }
    return answer;
}

struct SessionLimit {
    explicit SessionLimit(int n) : previous(SchemeReplController::maxSessions()) { SchemeReplController::setMaxSessions(n); }
    ~SessionLimit() { SchemeReplController::setMaxSessions(previous); }
    int previous;
};

// A source standing in for a language service.
class FakeServiceSource final : public ex::AssistSource {
public:
    QString id() const override { return "service"; }
    int priority() const override { return ex::kAssistPriorityService; }
    bool handles(const ex::AssistRequest& r) const override { return r.providerId == "gambit"; }
    void complete(const ex::AssistRequest& r, std::function<void(ex::AssistResult)> done) override {
        ++calls;
        ex::CompletionItem item{"car", "from the service", "service doc", "car", 0, 0};
        const auto token = ex::identifierAt(r.text, r.cursor, ex::TokenSyntax::Scheme);
        item.replaceStart = token.start;
        item.replaceEnd = token.end;
        ex::CompletionItem only{"service-only", "svc", {}, "service-only", token.start, token.end};
        done({id(), priority(), ex::validatedCompletions({item, only}, r.text, r.cursor), std::nullopt, true});
    }
    void hover(const ex::AssistRequest&, std::function<void(ex::AssistResult)> done) override {
        done({id(), priority(), {}, ex::HoverInfo{"service hover", 1, 4}, true});
    }
    int calls = 0;
};

}  // namespace

TEST_CASE("assist: static Scheme names come before any session, and nothing starts", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    QSignalSpy running(&controller, &SchemeReplController::runningChanged);

    const QVariantMap info = controller.assistInfo("zinc-repl");
    CHECK(info.value("language") == "scheme");
    CHECK(info.value("highlighter") == "scheme");
    CHECK(controller.assistInfo("zinc-repl-gambit").value("highlighter") == "scheme");
    CHECK(controller.assistInfo("cpp").isEmpty());

    const QVariantMap result = controller.requestCompletions("c1", "zinc-repl", "(string-ap)", 9, 1, false);
    REQUIRE_FALSE(result.isEmpty());
    CHECK(labelsOf(result.value("items").toList()).contains("string-append"));
    CHECK(itemNamed(result.value("items").toList(), "string-append").value("detail").toString()
          .startsWith("(string-append"));
    CHECK(itemNamed(result.value("items").toList(), "string-append").value("start") == 1);
    CHECK(itemNamed(result.value("items").toList(), "string-append").value("end") == 10);

    const QVariantMap hover = controller.requestHover("c1", "zinc-repl", "(string-append a b)", 4, 1);
    CHECK(hover.value("hover").toMap().value("contents").toString().startsWith("(string-append"));

    // The Gambit cell gets Gambit's names.
    CHECK(labelsOf(controller.requestCompletions("g1", "zinc-repl-gambit", "(thread-sta", 11, 1, false)
                       .value("items").toList()).contains("thread-start!"));
    CHECK(labelsOf(controller.requestCompletions("c1", "zinc-repl", "(thread-sta", 11, 2, false)
                       .value("items").toList()).isEmpty());

    // A query is not a Run: no session, no cell, no process.
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(controller.cellIds().isEmpty());
    CHECK_FALSE(controller.hasSession("c1"));
    CHECK(running.count() == 0);
    // Not a REPL fence, a bad offset and an oversized snapshot are refused.
    CHECK(controller.requestCompletions("x", "cpp", "foo", 3, 1, false).isEmpty());
    CHECK(controller.requestCompletions("c1", "zinc-repl", "(a", 9, 1, false).isEmpty());
    CHECK(controller.requestCompletions("c1", "zinc-repl", QString(70000, 'a'), 3, 1, false).isEmpty());
}

TEST_CASE("assist: an empty prefix lists names only on request", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    CHECK(controller.requestCompletions("c", "zinc-repl", "()", 1, 1, false).value("items").toList().isEmpty());
    CHECK(controller.requestCompletions("c", "zinc-repl", "()", 1, 2, true).value("items").toList().size() == 200);
}

TEST_CASE("assist: a running session adds its new bindings above the static names", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    // Static first: the new binding is not known before the Run.
    CHECK_FALSE(labelsOf(controller.requestCompletions("c", "zinc-repl", "(my-", 4, 1, true).value("items").toList())
                    .contains("my-radius"));
    REQUIRE(runAndWait(controller, "c", "(define my-radius 3) (define (my-area r) (* r r))"));
    controller.noteDocumentState("c", 2, 4);

    const Answer answer = completeAndWait(controller, "c", "zinc-repl", "(my-", 4, 2);
    REQUIRE(answer.arrived);
    CHECK_FALSE(answer.pending);
    CHECK(labelsOf(answer.items).mid(0, 2) == QStringList{"my-area", "my-radius"});  // live first
    CHECK(itemNamed(answer.items, "my-area").value("detail").toString().startsWith("procedure"));
    CHECK(SchemeReplController::liveAssistQueryCount() >= 1);

    // Built-ins still come from the catalogue, in the same list.
    const Answer builtin = completeAndWait(controller, "c", "zinc-repl", "(string-ap", 10, 3);
    CHECK(labelsOf(builtin.items).contains("string-append"));

    // Hover on a live name.
    QSignalSpy hovers(&controller, &SchemeReplController::assistHover);
    const QVariantMap h = controller.requestHover("c", "zinc-repl", "(my-area 2)", 3, 3);
    CHECK(h.value("pending").toBool());
    REQUIRE(QTest::qWaitFor([&] { return hovers.count() > 0 && !hovers.last().at(3).toBool(); }, 10000));
    CHECK(hovers.last().at(2).toMap().value("contents").toString().startsWith("my-area: defined in"));
}

TEST_CASE("assist: Gambit cells list their bindings too", "[repl-assist][gambit]") {
#if defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)
    SchemeReplController controller;
    useHelpers(controller);
    REQUIRE(runAndWait(controller, "g", "(define gambit-defined 1)", "zinc-repl-gambit"));
    controller.noteDocumentState("g", 1, 6);
    const Answer answer = completeAndWait(controller, "g", "zinc-repl-gambit", "(gambit-d", 9, 1);
    REQUIRE(answer.arrived);
    CHECK(labelsOf(answer.items) == QStringList{"gambit-defined"});
#else
    SKIP("no Gambit helper");
#endif
}

TEST_CASE("assist: replies for an edited document, another caret or a cancel are dropped", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    REQUIRE(runAndWait(controller, "c", "(define late-name 1)"));
    QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);

    // Edited while the query is in flight.
    controller.noteDocumentState("c", 1, 5);
    QVariantMap first = controller.requestCompletions("c", "zinc-repl", "(late", 5, 1, false);
    REQUIRE(first.value("pending").toBool());
    controller.noteDocumentState("c", 2, 5);  // revision moved
    QTest::qWait(400);
    CHECK(spy.count() == 0);

    // The caret moved.
    first = controller.requestCompletions("c", "zinc-repl", "(late", 5, 3, false);
    controller.noteDocumentState("c", 3, 2);
    QTest::qWait(400);
    CHECK(spy.count() == 0);

    // Cancelled (focus left, popup closed).
    first = controller.requestCompletions("c", "zinc-repl", "(late", 5, 4, false);
    controller.cancelAssist("c");
    QTest::qWait(400);
    CHECK(spy.count() == 0);

    // A newer query supersedes an older one: only the newer answers.
    const QVariantMap older = controller.requestCompletions("c", "zinc-repl", "(late", 5, 5, false);
    const QVariantMap newer = controller.requestCompletions("c", "zinc-repl", "(late", 5, 5, false);
    REQUIRE(QTest::qWaitFor([&] { return spy.count() > 0; }, 10000));
    QTest::qWait(200);
    for (const auto& args : spy) CHECK(args.at(1).toLongLong() == newer.value("ticket").toLongLong());
    CHECK(older.value("ticket") != newer.value("ticket"));

    // A reply for another cell never reaches this one: separate state.
    spy.clear();
    controller.requestCompletions("other", "zinc-repl", "(late", 5, 1, false);
    QTest::qWait(300);
    CHECK(spy.count() == 0);  // no session there: nothing pending, nothing late
}

TEST_CASE("assist: Run cancels a query in flight and keeps the session", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    REQUIRE(runAndWait(controller, "c", "(define run-wins 1)"));
    QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);
    const QVariantMap query = controller.requestCompletions("c", "zinc-repl", "(run", 4, 1, false);
    REQUIRE(query.value("pending").toBool());
    REQUIRE(controller.run("c", "(+ 1 2)"));  // before the answer is processed
    CHECK(QTest::qWaitFor([&] { return !controller.isRunning("c"); }, 15000));
    QTest::qWait(200);
    CHECK(spy.count() == 0);
    CHECK(controller.hasSession("c"));
    const QVariantList t = controller.transcript("c");
    CHECK(t.last().toMap().value("text").toString() == "3");
    // Healthy afterwards.
    CHECK(completeAndWait(controller, "c", "zinc-repl", "(run", 4, 2).items.size() >= 1);
}

TEST_CASE("assist: a busy session serves the cached names, then Stop clears them", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    REQUIRE(runAndWait(controller, "c", "(define cached-name 1)"));
    controller.noteDocumentState("c", 1, 7);
    REQUIRE(completeAndWait(controller, "c", "zinc-repl", "(cached", 7, 1).arrived);  // fills the cache

    REQUIRE(controller.run("c", "(let spin () (spin))"));
    REQUIRE(controller.isRunning("c"));
    // Busy: the helper is not asked; the answer is synchronous and holds the cached name.
    const QVariantMap busy = controller.requestCompletions("c", "zinc-repl", "(cached", 7, 2, false);
    CHECK_FALSE(busy.value("pending").toBool());
    CHECK(labelsOf(busy.value("items").toList()) == QStringList{"cached-name"});
    // Static names still work too.
    CHECK(labelsOf(controller.requestCompletions("c", "zinc-repl", "(string-ap", 10, 3, false)
                       .value("items").toList()).contains("string-append"));

    controller.stop("c");
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("c"); }, 5000));
    CHECK_FALSE(controller.hasSession("c"));
    // The session and its bindings are gone: no live names, static ones remain.
    const QVariantMap after = controller.requestCompletions("c", "zinc-repl", "(cached", 7, 4, false);
    CHECK(labelsOf(after.value("items").toList()).isEmpty());
    CHECK_FALSE(after.value("pending").toBool());
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("assist: a restarted session invalidates replies of the old one", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    REQUIRE(runAndWait(controller, "c", "(define old-gen 1)"));
    QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);
    controller.noteDocumentState("c", 1, 4);
    controller.requestCompletions("c", "zinc-repl", "(old", 4, 1, false);
    controller.stop("c");  // the session ends with the query in flight
    QTest::qWait(300);
    CHECK(spy.count() == 0);
    REQUIRE(runAndWait(controller, "c", "(define new-gen 2)"));
    const Answer answer = completeAndWait(controller, "c", "zinc-repl", "(", 1, 2, true);
    CHECK(labelsOf(answer.items).contains("new-gen"));
    CHECK_FALSE(labelsOf(answer.items).contains("old-gen"));
}

TEST_CASE("assist: another source plugs in and merges live > service > static", "[repl-assist][seam]") {
#if defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)
    SchemeReplController controller;
    useHelpers(controller);
    auto service = std::make_shared<FakeServiceSource>();
    SchemeReplController::addAssistSource(service);
    struct Remove {
        std::shared_ptr<FakeServiceSource> s;
        ~Remove() { SchemeReplController::removeAssistSource(s); }
    } remove{service};

    // No session: service answers beat the static catalogue's for the same label.
    const QVariantMap result = controller.requestCompletions("g", "zinc-repl-gambit", "(ca", 3, 1, false);
    const QVariantList items = result.value("items").toList();
    CHECK(service->calls == 1);
    CHECK(itemNamed(items, "car").value("detail") == "from the service");
    CHECK(itemNamed(items, "car").value("documentation") == "service doc");
    CHECK(labelsOf(items).contains("service-only"));
    CHECK(labelsOf(items).contains("call-with-current-continuation"));  // static, below
    CHECK(labelsOf(items).indexOf("car") < labelsOf(items).indexOf("call-with-current-continuation"));
    // A Biwa cell is not the service's business.
    controller.requestCompletions("c", "zinc-repl", "(ca", 3, 1, false);
    CHECK(service->calls == 1);

    // With a live session its binding wins over both.
    REQUIRE(runAndWait(controller, "g", "(define (car-like x) x)", "zinc-repl-gambit"));
    controller.noteDocumentState("g", 2, 3);
    const Answer live = completeAndWait(controller, "g", "zinc-repl-gambit", "(car", 4, 2);
    CHECK(labelsOf(live.items).indexOf("car-like") < labelsOf(live.items).indexOf("service-only"));
    // The service's hover is preferred to the static one.
    const QVariantMap hover = controller.requestHover("g", "zinc-repl-gambit", "(car x)", 2, 2);
    CHECK(hover.value("hover").toMap().value("contents") == "service hover");
#else
    SKIP("no Gambit helper");
#endif
}

TEST_CASE("assist: a released cell forgets its query", "[repl-assist]") {
    SchemeReplController controller;
    useHelpers(controller);
    REQUIRE(runAndWait(controller, "c", "(define gone 1)"));
    QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);
    controller.requestCompletions("c", "zinc-repl", "(go", 3, 1, false);
    controller.release("c");
    QTest::qWait(300);
    CHECK(spy.count() == 0);
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("assist: an extension's language completes through its adapter", "[repl-assist][external-repl]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    QTemporaryDir packages;
    const QString target = QDir(packages.path()).filePath("python-repl");
    REQUIRE(QDir().mkpath(target));
    for (const char* name : {"manifest.json", "adapter.py"}) {
        REQUIRE(QFile::copy(QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/packages/python-repl/") + name,
                            target + "/" + name));
    }
    qputenv("ZINC_REPL_TRUST_EXTERNAL", "1");
    struct Unset { ~Unset() { qunsetenv("ZINC_REPL_TRUST_EXTERNAL"); } } unset;
    zinc::ui::ExtensionRegistry registry(packages.path());
    SchemeReplController controller;
    controller.setRegistry(&registry);
    useHelpers(controller);
    const QString fence = "zinc-repl:org.example.python-repl/python";

    const QVariantMap info = controller.assistInfo(fence);
    REQUIRE_FALSE(info.isEmpty());
    CHECK(info.value("language") == "python");
    CHECK(info.value("highlighter") == "python");

    // Before a session there is nothing to ask: no static names, no process started.
    CHECK(controller.requestCompletions("p", fence, "pri", 3, 1, false).value("items").toList().isEmpty());
    CHECK(SchemeReplController::liveSessionCount() == 0);

    REQUIRE(runAndWait(controller, "p", "def greet_world(name):\n    return name\n", fence));
    controller.noteDocumentState("p", 2, 7);
    const Answer answer = completeAndWait(controller, "p", fence, "greet_w", 7, 2);
    REQUIRE(answer.arrived);
    CHECK(labelsOf(answer.items) == QStringList{"greet_world"});
    CHECK(itemNamed(answer.items, "greet_world").value("start") == 0);

    // Emoji before the word: offsets stay UTF-16.
    const QString text = QString("s = '") + QString::fromUtf8("\xF0\x9F\x98\x80") + "'; greet_w";
    controller.noteDocumentState("p", 3, text.size());
    const Answer emoji = completeAndWait(controller, "p", fence, text, text.size(), 3);
    REQUIRE(emoji.arrived);
    CHECK(itemNamed(emoji.items, "greet_world").value("start").toInt() == text.size() - 7);

    // Busy: nothing is sent to the adapter; Run is not delayed.
    REQUIRE(controller.run("p", "import time\ntime.sleep(1)\n", fence));
    const QVariantMap busy = controller.requestCompletions("p", fence, "greet_w", 7, 4, false);
    CHECK(busy.value("items").toList().isEmpty());
    CHECK_FALSE(busy.value("pending").toBool());
    REQUIRE(QTest::qWaitFor([&] { return !controller.isRunning("p"); }, 15000));
}


// ---- Token colouring ------------------------------------------------------------------------------

#include "ui/CodeHighlighter.hpp"
#include "ui/CodeTokenizer.hpp"

namespace {

using zinc::ui::CodeToken;
using zinc::ui::TokenKind;

// "kind:text" for every token of `source` (state carried line to line), for readable assertions.
QStringList tokensOf(const QString& language, const QString& source) {
    QStringList out;
    int state = 0;
    for (const QString& line : source.split('\n')) {
        int next = 0;
        for (const CodeToken& t : zinc::ui::tokenizeLine(language, line, state, &next)) {
            static const char* names[] = {"comment", "string", "number", "keyword", "constant", "punct"};
            out << QString("%1:%2").arg(names[static_cast<int>(t.kind)], line.mid(t.start, t.length));
        }
        state = next;
    }
    return out;
}

}  // namespace

TEST_CASE("highlight: Scheme tokens", "[repl-assist][highlight]") {
    CHECK(tokensOf("scheme", "(define x 42) ; note") ==
          QStringList{"keyword:define", "number:42", "comment:; note"});
    CHECK(tokensOf("scheme", "(display \"a b\" #t #\\space 'sym `(,x ,@y))") ==
          QStringList{"string:\"a b\"", "constant:#t", "constant:#\\space", "punct:'", "punct:`", "punct:,",
                      "punct:,@"});
    CHECK(tokensOf("scheme", "1.5 -3 +2e3 1/2 .5 #xFF abc1 -") ==
          QStringList{"number:1.5", "number:-3", "number:+2e3", "number:1/2", "number:.5", "number:#xFF"});
    // `;` inside a string is not a comment; escapes do not end a string.
    CHECK(tokensOf("scheme", R"((a "x;y\"z" b))") == QStringList{R"(string:"x;y\"z")"});
    // Block comments nest and span lines; datum comments cover the next datum.
    CHECK(tokensOf("scheme", "a #| one #| two |# still\nmore |# (if 1 2)") ==
          QStringList{"comment:#| one #| two |# still", "comment:more |#", "keyword:if", "number:1", "number:2"});
    CHECK(tokensOf("scheme", "(a #;(skip me 1) 2) #;x y") ==
          QStringList{"comment:#;(skip me 1)", "number:2", "comment:#;x"});
    // A string spans lines.
    CHECK(tokensOf("scheme", "(f \"one\ntwo\" 3)") == QStringList{"string:\"one", "string:two\"", "number:3"});
    // Unknown identifiers are plain; a quote char literal does not open a string.
    CHECK(tokensOf("scheme", "(foo #\\\" bar)") == QStringList{"constant:#\\\""});
    // Other languages colour nothing.
    CHECK(tokensOf("cpp", "int x = 1; // c").isEmpty());
}

TEST_CASE("highlight: Python tokens", "[repl-assist][highlight]") {
    CHECK(tokensOf("python", "def f(x): return x + 1  # add") ==
          QStringList{"keyword:def", "keyword:return", "number:1", "comment:# add"});
    CHECK(tokensOf("python", "s = f'a{b}' + \"x\\\"y\" + r'\\d' + None") ==
          QStringList{"string:f'a{b}'", "string:\"x\\\"y\"", "string:r'\\d'", "constant:None"});
    CHECK(tokensOf("python", "x = '''one\ntwo # not a comment\nthree''' + 2") ==
          QStringList{"string:'''one", "string:two # not a comment", "string:three'''", "number:2"});
    CHECK(tokensOf("python", "0x1F 1_000 3.14e-2 .5 name1") ==
          QStringList{"number:0x1F", "number:1_000", "number:3.14e-2", "number:.5"});
    CHECK(tokensOf("python", "# only a comment") == QStringList{"comment:# only a comment"});
    CHECK(tokensOf("python", "if True and not False: pass") ==
          QStringList{"keyword:if", "constant:True", "keyword:and", "keyword:not", "constant:False",
                      "keyword:pass"});
}

TEST_CASE("highlight: the highlighter colours a TextEdit document and follows the language", "[repl-assist][highlight]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Item {
            property alias edit: edit
            property alias highlighter: hl
            TextEdit { id: edit; text: "(define x 1) ; hi\n\"str\"" }
            CodeHighlighter {
                id: hl
                document: edit.textDocument
                language: "scheme"
                colors: ({ "keyword": "#ff0000", "comment": "#00ff00", "string": "#0000ff", "number": "#123456" })
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/HighlightHost.qml"));
    REQUIRE_FALSE(component.isError());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* edit = host->property("edit").value<QQuickItem*>();
    auto* hl = host->property("highlighter").value<QObject*>();
    REQUIRE(edit);
    CHECK(hl->property("active").toBool());
    auto* doc = edit->property("textDocument").value<QQuickTextDocument*>()->textDocument();

    const auto colorAt = [&](int line, int column) {
        const QTextBlock block = doc->findBlockByNumber(line);
        for (const auto& range : block.layout()->formats()) {
            if (column >= range.start && column < range.start + range.length) {
                return range.format.foreground().color().name();
            }
        }
        return QString();
    };
    CHECK(colorAt(0, 1) == "#ff0000");   // define
    CHECK(colorAt(0, 10) == "#123456");  // the number
    CHECK(colorAt(0, 13) == "#00ff00");  // comment
    CHECK(colorAt(1, 2) == "#0000ff");   // string
    CHECK(colorAt(0, 9) == "");          // plain text keeps the text colour

    // Editing re-colours; the language switches the rules; an unknown language colours nothing.
    edit->setProperty("text", "(if #t 2)");
    CHECK(colorAt(0, 1) == "#ff0000");
    hl->setProperty("language", "cpp");
    CHECK_FALSE(hl->property("active").toBool());
    CHECK(colorAt(0, 1) == "");
    hl->setProperty("language", "python");
    CHECK(hl->property("active").toBool());
    edit->setProperty("text", "def f(): pass");
    CHECK(colorAt(0, 1) == "#ff0000");
}

// ---- Editor ---------------------------------------------------------------------------------------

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

// An editor showing paragraph "a", REPL cell "r" (content `source`, fence `fence`), paragraph "c".
std::unique_ptr<QObject> createEditorHost(QQmlEngine& engine, const QString& source,
                                          const QString& fence = QStringLiteral("zinc-repl")) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    engine.rootContext()->setContextProperty(QStringLiteral("testCellSource"), source);
    engine.rootContext()->setContextProperty(QStringLiteral("testCellFence"), fence);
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
                editor.blocksModel.append({blockId: "a", blockType: "paragraph", content: "Before"})
                editor.blocksModel.append({blockId: "r", blockType: "code", language: testCellFence,
                                           content: testCellSource})
                editor.blocksModel.append({blockId: "c", blockType: "paragraph", content: "After"})
            }
        }
    )qml", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ReplAssistHost.qml")));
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
    QTest::qWait(200);
    return host;
}

struct CellHandles {
    QObject* editor = nullptr;
    QObject* cell = nullptr;
    QQuickItem* input = nullptr;     // the TextEdit
    QObject* assist = nullptr;       // CodeAssist
    QQuickWindow* window = nullptr;
};

CellHandles handlesOf(QObject* host) {
    CellHandles h;
    h.window = qobject_cast<QQuickWindow*>(host);
    h.editor = host->property("editor").value<QObject*>();
    h.cell = evalIn(h.editor, "blockItemAt(1).blockControl").value<QObject*>();
    REQUIRE(h.cell);
    REQUIRE(h.cell->objectName() == "replBlock");
    h.input = h.cell->property("textControl").value<QQuickItem*>();
    REQUIRE(h.input);
    h.assist = h.cell->findChild<QObject*>("codeAssist");
    REQUIRE(h.assist);
    return h;
}

// Puts the caret at the end of `text` in the cell's input.
void setInput(const CellHandles& h, const QString& text, int cursor = -1) {
    h.input->forceActiveFocus();
    h.input->setProperty("text", text);
    h.input->setProperty("cursorPosition", cursor < 0 ? text.size() : cursor);
    QTest::qWait(30);
}

QObject* popupOf(const CellHandles& h) { return h.cell->findChild<QObject*>("completionPopup"); }

bool popupOpen(const CellHandles& h) {
    return h.assist->property("popupOpen").toBool();
}

QStringList popupLabels(const CellHandles& h) {
    return labelsOf(h.assist->property("items").toList());
}

// A source that holds its answer until the test lets it go.
class DelayedSource final : public ex::AssistSource {
public:
    QString id() const override { return "delayed"; }
    int priority() const override { return ex::kAssistPriorityService; }
    bool handles(const ex::AssistRequest& r) const override { return r.providerId == "biwa"; }
    void complete(const ex::AssistRequest& r, std::function<void(ex::AssistResult)> done) override {
        request = r;
        pending = std::move(done);
    }
    void hover(const ex::AssistRequest&, std::function<void(ex::AssistResult)> done) override {
        done({id(), priority(), {}, std::nullopt, false});
    }
    void release() {
        auto token = ex::identifierAt(request.text, request.cursor, ex::TokenSyntax::Scheme);
        ex::CompletionItem item{"delayed-item", "late", {}, "delayed-item", token.start, token.end};
        auto done = std::move(pending);
        pending = nullptr;
        if (done) done({id(), priority(), ex::validatedCompletions({item}, request.text, request.cursor), std::nullopt, true});
    }
    ex::AssistRequest request;
    std::function<void(ex::AssistResult)> pending;
};

}  // namespace

TEST_CASE("assist editor: a REPL cell is coloured and offers static names before any Run",
          "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "(define x 1) ; hi");
    const CellHandles h = handlesOf(host.get());

    // Coloured from the first frame: a highlighter is attached to the input for the cell's language.
    auto* highlighter = h.cell->findChild<QObject*>("codeHighlighter");
    REQUIRE(highlighter);
    CHECK(highlighter->property("active").toBool());
    CHECK(highlighter->property("language") == "scheme");

    setInput(h, "(string-ap");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    QTest::qWait(50);
    REQUIRE(popupOpen(h));
    CHECK(popupLabels(h).contains("string-append"));
    CHECK(h.input->property("text") == "(string-ap");  // Ctrl+Space inserted nothing

    // Nothing ran, nothing started.
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(evalIn(h.editor, "replController.cellIds().length").toInt() == 0);
}

TEST_CASE("assist editor: Return accepts as one undo step and Ctrl+Return still runs",
          "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "");
    const CellHandles h = handlesOf(host.get());

    setInput(h, "(display (string-ap)", 19);
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    QTest::qWait(50);
    REQUIRE(popupOpen(h));
    REQUIRE(popupLabels(h).contains("string-append"));
    // Move to string-append (alphabetical: string-append comes first after "string-ap" filtering).
    const int index = popupLabels(h).indexOf("string-append");
    for (int i = 0; i < index; ++i) QTest::keyClick(h.window, Qt::Key_Down);
    CHECK(h.assist->property("currentIndex").toInt() == index);
    QTest::keyClick(h.window, Qt::Key_Return);
    QTest::qWait(30);
    CHECK(h.input->property("text") == "(display (string-append)");
    CHECK(h.input->property("cursorPosition") == 23);
    CHECK_FALSE(popupOpen(h));
    // The model has the new text (it went through the editor's normal change path).
    QTest::qWait(60);
    CHECK(evalIn(h.editor, "blocksModel.get(1).content").toString() == "(display (string-append)");
    // One undo step puts the typed prefix back.
    REQUIRE(h.input->property("canUndo").toBool());
    QMetaObject::invokeMethod(h.input, "undo");
    CHECK(h.input->property("text") == "(display (string-ap)");

    // Tab accepts too; Escape closes without changing anything.
    setInput(h, "(string-ap", 10);
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(popupOpen(h));
    QTest::keyClick(h.window, Qt::Key_Escape);
    CHECK_FALSE(popupOpen(h));
    CHECK(h.input->property("text") == "(string-ap");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(popupOpen(h));
    QTest::keyClick(h.window, Qt::Key_Tab);
    CHECK(h.input->property("text").toString().startsWith("(string-ap"));
    CHECK(h.input->property("text").toString().size() > 10);
    CHECK_FALSE(h.input->property("text").toString().contains('\t'));

    // With the popup open, Ctrl+Return runs the cell (and closes the popup); it does not accept.
    setInput(h, "(+ 1 2)", 3);
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(popupOpen(h));
    QTest::keyClick(h.window, Qt::Key_Return, Qt::ControlModifier);
    REQUIRE(QTest::qWaitFor([&] { return !h.cell->property("running").toBool() && h.cell->property("entries").toList().size() >= 2; }, 15000));
    CHECK(h.cell->property("entries").toList().last().toMap().value("text") == "3");
    CHECK(h.input->property("text") == "(+ 1 2)");
    CHECK_FALSE(popupOpen(h));
}

TEST_CASE("assist editor: arrow keys move through the list without closing it or moving the caret",
          "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "");
    const CellHandles h = handlesOf(host.get());

    // A line below the caret: an unconsumed Down would move the caret there and close the list.
    setInput(h, "(string-\n(+ 1 2)", 8);
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    QTest::qWait(50);
    REQUIRE(popupOpen(h));
    const QStringList labels = popupLabels(h);
    REQUIRE(labels.size() >= 3);

    QTest::keyClick(h.window, Qt::Key_Down);
    QTest::keyClick(h.window, Qt::Key_Down);
    QTest::qWait(250);  // past the refresh delay
    CHECK(popupOpen(h));
    CHECK(h.assist->property("currentIndex").toInt() == 2);
    CHECK(h.input->property("cursorPosition") == 8);
    QTest::keyClick(h.window, Qt::Key_Up);
    QTest::qWait(250);
    CHECK(popupOpen(h));
    CHECK(h.assist->property("currentIndex").toInt() == 1);
    CHECK(h.input->property("cursorPosition") == 8);

    QTest::keyClick(h.window, Qt::Key_Return);
    QTest::qWait(30);
    CHECK(h.input->property("text").toString().startsWith("(" + labels.at(1) + "\n"));
    CHECK_FALSE(popupOpen(h));
}

TEST_CASE("assist editor: typing opens the list after a pause and starts no session",
          "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "");
    const CellHandles h = handlesOf(host.get());
    h.input->forceActiveFocus();
    for (const char* c = "(string-ap"; *c; ++c) QTest::keyClick(h.window, *c);
    CHECK_FALSE(popupOpen(h));  // still within the debounce interval, or just closed
    REQUIRE(QTest::qWaitFor([&] { return popupOpen(h); }, 2000));
    CHECK(popupLabels(h).contains("string-append"));
    // Typing on narrows the list; leaving the word closes it.
    QTest::keyClick(h.window, 'p');
    REQUIRE(QTest::qWaitFor([&] { return popupLabels(h).contains("string-append") && popupOpen(h); }, 2000));
    QTest::keyClick(h.window, ' ');
    REQUIRE(QTest::qWaitFor([&] { return !popupOpen(h); }, 2000));
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK(evalIn(h.editor, "replController.cellIds().length").toInt() == 0);
}

TEST_CASE("assist editor: hovering a name shows its signature, and starts no session",
          "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "(string-append \"a\" \"b\")");
    const CellHandles h = handlesOf(host.get());
    const QRectF rect = h.input->property("textDocument").isValid() ? QRectF() : QRectF();
    Q_UNUSED(rect);
    QRectF caret;
    QMetaObject::invokeMethod(h.input, "positionToRectangle", Q_RETURN_ARG(QRectF, caret), Q_ARG(int, 5));
    const QPointF onName = h.input->mapToScene(QPointF(caret.x() + 2, caret.y() + caret.height() / 2));
    QTest::mouseMove(h.window, QPoint(static_cast<int>(onName.x()), static_cast<int>(onName.y())));
    QTest::mouseMove(h.window, QPoint(static_cast<int>(onName.x()) + 1, static_cast<int>(onName.y())));
    auto* tip = h.cell->findChild<QObject*>("hoverTip");
    REQUIRE(tip);
    REQUIRE(QTest::qWaitFor([&] { return tip->property("visible").toBool(); }, 3000));
    auto* text = h.cell->findChild<QObject*>("hoverText");
    CHECK(text->property("text").toString().startsWith("(string-append"));
    CHECK(SchemeReplController::liveSessionCount() == 0);

    // Moving the pointer away hides it; typing hides it too.
    QTest::mouseMove(h.window, QPoint(2, 2));
    CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool(); }, 1000));
    // Over a string literal or blank space there is nothing to show.
    QMetaObject::invokeMethod(h.input, "positionToRectangle", Q_RETURN_ARG(QRectF, caret), Q_ARG(int, 18));
    const QPointF onString = h.input->mapToScene(QPointF(caret.x() + 2, caret.y() + caret.height() / 2));
    QTest::mouseMove(h.window, QPoint(static_cast<int>(onString.x()), static_cast<int>(onString.y())));
    QTest::mouseMove(h.window, QPoint(static_cast<int>(onString.x()) + 1, static_cast<int>(onString.y())));
    QTest::qWait(900);
    CHECK_FALSE(tip->property("visible").toBool());
}

TEST_CASE("assist editor: a late answer after an edit or a cell switch is dropped", "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "");
    const CellHandles h = handlesOf(host.get());
    auto source = std::make_shared<DelayedSource>();
    SchemeReplController::addAssistSource(source);
    struct Remove {
        std::shared_ptr<DelayedSource> s;
        ~Remove() { SchemeReplController::removeAssistSource(s); }
    } remove{source};

    // Edited after asking: the answer is for an older document.
    setInput(h, "(string-ap");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(popupOpen(h));
    REQUIRE(source->pending);
    QTest::keyClick(h.window, 'p');
    source->release();
    QTest::qWait(300);
    CHECK_FALSE(popupLabels(h).contains("delayed-item"));

    // The caret moved: dropped as well.
    setInput(h, "(string-ap");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(source->pending);
    QTest::keyClick(h.window, Qt::Key_Left);
    source->release();
    QTest::qWait(300);
    CHECK_FALSE(popupLabels(h).contains("delayed-item"));

    // Still current: applied.
    setInput(h, "(string-ap");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(source->pending);
    source->release();
    QTest::qWait(100);
    CHECK(popupLabels(h).contains("delayed-item"));

    // Focus moves to another block: the popup closes and a late answer shows nothing anywhere.
    setInput(h, "(string-ap");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(source->pending);
    evalIn(h.editor, "focusBlockAt(2, 0)");
    QTest::qWait(100);
    CHECK_FALSE(popupOpen(h));
    source->release();
    QTest::qWait(200);
    CHECK_FALSE(popupOpen(h));
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("assist editor: live names appear after a Run and Run closes the list", "[repl-assist][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "(define my-radius 3)");
    const CellHandles h = handlesOf(host.get());
    h.input->forceActiveFocus();
    QTest::keyClick(h.window, Qt::Key_Return, Qt::ControlModifier);
    REQUIRE(QTest::qWaitFor([&] { return !h.cell->property("running").toBool()
                                          && h.cell->property("entries").toList().size() >= 1; }, 15000));
    CHECK(SchemeReplController::liveSessionCount() == 1);

    setInput(h, "(my-r");
    QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
    REQUIRE(QTest::qWaitFor([&] { return popupLabels(h).contains("my-radius"); }, 5000));
    CHECK(popupLabels(h).first() == "my-radius");  // live names sort above the catalogue's
    QTest::keyClick(h.window, Qt::Key_Return);
    CHECK(h.input->property("text") == "(my-radius");
}


// ---- Measurements ---------------------------------------------------------------------------------

#include <QElapsedTimer>
#include <algorithm>
#include <cstdio>

namespace {

double medianMs(QList<double> values) {
    std::sort(values.begin(), values.end());
    return values.isEmpty() ? 0 : values[values.size() / 2];
}

// 2000 one-line definitions (about 48 KB, under the 64 KiB cell limit), then a partial name.
QString bigCell() {
    QStringList lines;
    for (int i = 0; i < 2000; ++i) lines << QStringLiteral("(define (fn%1 x) (+ x %1))").arg(i);
    return lines.join('\n');
}

}  // namespace

TEST_CASE("assist: latency on a 2000-line cell", "[repl-assist][measure]") {
    SchemeReplController controller;
    useHelpers(controller);
    const QString code = bigCell();
    const QString text = code + "\n(fn19";
    qint64 revision = 1;
    struct Row { const char* fence; const char* label; };
    QList<Row> rows{{"zinc-repl", "Biwa"}};
#if defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)
    rows.append(Row{"zinc-repl-gambit", "Gambit"});
#endif
    for (const Row& row : rows) {
        const QString cell = QString("big-") + row.label;
        QElapsedTimer run;
        run.start();
        REQUIRE(runAndWait(controller, cell, code, row.fence));
        const qint64 runMs = run.elapsed();

        QList<double> staticMs;
        QList<double> liveMs;
        for (int i = 0; i < 15; ++i) {
            controller.noteDocumentState(cell, ++revision, text.size());
            QElapsedTimer t;
            t.start();
            const QVariantMap sync = controller.requestCompletions(cell, row.fence, text, text.size(), revision, false);
            staticMs << t.nsecsElapsed() / 1e6;
            REQUIRE_FALSE(sync.isEmpty());
            const qint64 ticket = sync.value("ticket").toLongLong();
            QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);
            QElapsedTimer live;
            live.start();
            REQUIRE(QTest::qWaitFor([&] {
                for (const auto& a : spy) if (a.at(1).toLongLong() == ticket) return true;
                return false;
            }, 10000));
            liveMs << live.nsecsElapsed() / 1e6 + staticMs.last();
            if (i == 0) {
                QVariantList items = spy.last().at(2).toList();
                CHECK(labelsOf(items).contains("fn19"));
                CHECK(labelsOf(items).contains("fn1999"));
            }
        }
        std::fprintf(stderr,
                     "MEASURE %s: running the 2000-line cell %lld ms; static answer (call incl. 48 KB text marshalling) "
                     "median %.2f ms; live answer (static + helper round trip) median %.2f ms, max %.2f ms\n",
                     row.label, static_cast<long long>(runMs), medianMs(staticMs), medianMs(liveMs),
                     *std::max_element(liveMs.begin(), liveMs.end()));
        CHECK(medianMs(staticMs) < 100);
        CHECK(medianMs(liveMs) < 750);
    }
}

TEST_CASE("assist editor: the popup opens quickly in a 2000-line cell", "[repl-assist][measure][blockeditor]") {
    HelperEnv helper(ZINC_EXTENSION_HOST_PATH);
    QQmlEngine engine;
    auto host = createEditorHost(engine, "");
    const CellHandles h = handlesOf(host.get());
    QElapsedTimer load;
    load.start();
    setInput(h, bigCell() + "\n(string-ap");
    const qint64 loadMs = load.elapsed();  // assigns 48 KB and re-colours it
    QList<double> samples;
    for (int i = 0; i < 10; ++i) {
        QMetaObject::invokeMethod(h.assist, "close");
        QElapsedTimer t;
        t.start();
        QTest::keyClick(h.window, Qt::Key_Space, Qt::ControlModifier);
        samples << t.nsecsElapsed() / 1e6;
        REQUIRE(popupOpen(h));
    }
    std::fprintf(stderr,
                 "MEASURE editor: setting and colouring a 2000-line cell %lld ms; Ctrl+Space to open popup median %.2f ms\n",
                 static_cast<long long>(loadMs), medianMs(samples));
    CHECK(medianMs(samples) < 150);
}

#endif  // ZINC_EXTENSION_HOST_PATH
