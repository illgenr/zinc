// One behavior suite run against every available helper: the default Biwa helper and, when the
// build has -DZINC_GAMBIT_HELPER=ON, the experimental Gambit helper (plan/gambit-scheme.md,
// section 3). Both are driven as subprocesses exactly as the app drives them: ExtensionHostClient
// for one-shot commands and SchemeReplSession for REPL cells.
//
// Where the runtimes legitimately differ (dialect, not bug), a case asserts each runtime's value
// explicitly through `byRuntime`, with a comment naming the difference.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "extensions/UiSchema.hpp"
#include "fixtures.hpp"

#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QStringList>
#include <QString>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <memory>
#include <optional>
#include <vector>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

struct Helper {
    QString name;
    QString path;
};

std::vector<Helper> allHelpers() {
    std::vector<Helper> helpers{{QStringLiteral("biwa"), QStringLiteral(ZINC_EXTENSION_HOST_PATH)}};
#ifdef ZINC_EXTENSION_GAMBIT_HOST_PATH
    helpers.push_back({QStringLiteral("gambit"), QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH)});
#endif
    return helpers;
}

const QStringList kReadWrite{kCapSelectionRead, kCapSelectionReplace};

// ---- Pure helpers -------------------------------------------------------------------------

// The expected value for the runtime under test.
template <typename T>
T byRuntime(const Helper& h, const T& biwa, const T& gambit) {
    return h.name == QLatin1String("gambit") ? gambit : biwa;
}

bool isUnbound(const QString& message) {
    return message.contains(QLatin1String("nbound"));  // "unbound symbol" / "Unbound variable"
}

QString errorMessage(const ReplReply& r) { return r.error ? r.error->message : QString(); }
QString errorCode(const ReplReply& r) { return r.error ? r.error->code : QString(); }
QString valueOf(const ReplReply& r) { return r.value.value_or(QStringLiteral("<none>")); }

// ---- Drivers ------------------------------------------------------------------------------

RunOutcome runRequest(const Helper& h, const RunRequest& request, int maxMs = 30000) {
    ExtensionHostClient client;
    client.setHelperProgram(h.path);
    client.setKillGraceMs(1000);
    std::optional<RunOutcome> outcome;
    QEventLoop loop;
    client.run(request, [&](const RunOutcome& o) {
        outcome = o;
        loop.quit();
    });
    QTimer::singleShot(maxMs, &loop, &QEventLoop::quit);
    if (!outcome) loop.exec();
    REQUIRE(outcome.has_value());
    return *outcome;
}

RunOutcome runSource(const Helper& h, const QString& source, const QString& selection = {},
                     const QString& command = QStringLiteral("c")) {
    RunRequest request = sourceRequest(source, command, kReadWrite, selection);
    request.timeoutMs = 5000;
    return runRequest(h, request);
}

std::unique_ptr<SchemeReplSession> newSession(const Helper& h) {
    auto session = std::make_unique<SchemeReplSession>();
    session->setHelperProgram(h.path);
    session->setKillGraceMs(1000);
    return session;
}

ReplReply replEval(SchemeReplSession& session, const QString& source, int timeoutMs = 5000) {
    std::optional<ReplReply> reply;
    QEventLoop loop;
    session.evaluate(source, timeoutMs, [&](const ReplReply& r) {
        reply = r;
        loop.quit();
    });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!reply) loop.exec();
    REQUIRE(reply.has_value());
    return *reply;
}

// One evaluation in a fresh helper.
ReplReply evalOnce(const Helper& h, const QString& source) {
    const auto session = newSession(h);
    return replEval(*session, source);
}

// The written value of a successful single evaluation, "ERR <message>" on failure.
QString valueOnce(const Helper& h, const QString& source) {
    const ReplReply r = evalOnce(h, source);
    return r.error ? QStringLiteral("ERR ") + r.error->message : valueOf(r);
}

}  // namespace

#define FOR_EACH_HELPER(h) \
    const Helper h = GENERATE(from_range(allHelpers())); \
    INFO("helper: " << h.name.toStdString())

// ---- 1. Reference fixtures ----------------------------------------------------------------

TEST_CASE("parity: reference commands give the fixture results", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const RunOutcome sort = runRequest(
        h, fixtureRequest("packages/sort-lines", "sort",
                          readFixtureObject("protocol/sort-input.json").value("selection").toString()));
    REQUIRE(sort.ok());
    REQUIRE(sort.result->kind == ResultKind::ReplaceSelection);
    CHECK(sort.result->text == readFixtureObject("protocol/sort-result.json").value("text").toString());

    const RunOutcome count = runRequest(
        h, fixtureRequest("packages/word-count", "count",
                          readFixtureObject("protocol/count-input.json").value("selection").toString()));
    REQUIRE(count.ok());
    CHECK(count.result
          == CommandResult{ResultKind::Message,
                           readFixtureObject("protocol/count-result.json").value("text").toString()});
}

// ---- 2. Repeated definitions --------------------------------------------------------------

TEST_CASE("parity: repeated definitions replace earlier ones", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const auto session = newSession(h);
    CHECK(replEval(*session, "(define x 1)").ok());
    CHECK(replEval(*session, "(define x 2)").ok());
    CHECK(valueOf(replEval(*session, "x")) == "2");

    CHECK(replEval(*session, "(define (f) 'old)").ok());
    CHECK(valueOf(replEval(*session, "(f)")) == "old");
    CHECK(replEval(*session, "(define (f) 'new)").ok());
    CHECK(valueOf(replEval(*session, "(f)")) == "new");
}

TEST_CASE("parity: defining a command twice is an error", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runSource(
        h, "(define-command \"c\" (lambda () (message \"one\")))\n"
           "(define-command \"c\" (lambda () (message \"two\")))\n");
    REQUIRE_FALSE(outcome.ok());
    REQUIRE(outcome.error.has_value());
    INFO(outcome.error->message.toStdString());
    CHECK(outcome.error->message.contains(QLatin1String("c")));
    // Wording and code are asserted loosely: both must reject, whatever they call it.
    CHECK_FALSE(outcome.error->code.isEmpty());
}

// ---- 3. Output before errors --------------------------------------------------------------

TEST_CASE("parity: REPL output printed before an error is kept", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const ReplReply r = evalOnce(h, "(display \"a\") (car '())");
    CHECK(r.output == "a");
    CHECK(errorCode(r) == codes::kSchemeError);
    CHECK_FALSE(r.value.has_value());
}

TEST_CASE("parity: one-shot output before an error is kept in the log", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runSource(
        h, "(define-command \"c\" (lambda () (display \"before\") (car '())))\n");
    REQUIRE_FALSE(outcome.ok());
    CHECK(outcome.error->code == codes::kSchemeError);
    INFO(outcome.diagnostics.toStdString());
    CHECK(outcome.log.contains(QLatin1String("before")));
}

// ---- 4. Strings ---------------------------------------------------------------------------

TEST_CASE("parity: split, sort, join and list round trips", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    CHECK(valueOnce(h, "(string-split \"b,a,c\" \",\")") == "(\"b\" \"a\" \"c\")");
    CHECK(valueOnce(h, "(list-sort string<? (string-split \"b,a,c\" \",\"))") == "(\"a\" \"b\" \"c\")");
    CHECK(valueOnce(h, "(string-join (list-sort string<? (string-split \"b,a,c\" \",\")) \"-\")")
          == "\"a-b-c\"");
    CHECK(valueOnce(h, "(list->string (string->list \"h\xC3\xA9llo\"))")
          == QString::fromUtf8("\"h\xC3\xA9llo\""));
    CHECK(valueOnce(h, "(string-append \"a\" \"b\")") == "\"ab\"");
}

TEST_CASE("parity: dialect differences in string helpers", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    // Gambit's string-split also accepts a character separator; Biwa's requires a string.
    const QString charSplit = valueOnce(h, "(string-split \"b,a,c\" #\\,)");
    if (h.name == QLatin1String("gambit")) {
        CHECK(charSplit == "(\"b\" \"a\" \"c\")");
    } else {
        CHECK(charSplit.startsWith("ERR "));
    }
    // R7RS-style `sort` is unbound in both (Zinc exposes list-sort).
    CHECK(isUnbound(valueOnce(h, "(sort '(\"b\" \"a\") string<?)")));
}

// ---- 5. Numbers ---------------------------------------------------------------------------

TEST_CASE("parity: numbers shared by both runtimes", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    CHECK(valueOnce(h, "(+ 1 2 3)") == "6");
    CHECK(valueOnce(h, "(* 6 7)") == "42");
    CHECK(valueOnce(h, "(sqrt 16)") == "4");
    CHECK(valueOnce(h, "(sqrt 2)") == "1.4142135623730951");
    CHECK(valueOnce(h, "(number->string 255 16)") == "\"ff\"");
    CHECK(valueOnce(h, "(number->string 42)") == "\"42\"");
}

TEST_CASE("parity: numeric tower differences", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    // Biwa has only JS doubles: no bignums, no exact rationals, no leading-zero-less printing
    // difference. Gambit has the full tower and writes inexact numbers without a leading 0.
    CHECK(valueOnce(h, "(expt 2 100)")
          == byRuntime<QString>(h, "1.2676506002282294e+30", "1267650600228229401496703205376"));
    CHECK(valueOnce(h, "(/ 1 3)") == byRuntime<QString>(h, "0.3333333333333333", "1/3"));
    CHECK(valueOnce(h, "(/ 1. 3)") == byRuntime<QString>(h, "0.3333333333333333", ".3333333333333333"));
    // Inexact integers print as plain integers in Biwa, with a trailing dot in Gambit.
    CHECK(valueOnce(h, "(* 1.5 2)") == byRuntime<QString>(h, "3", "3."));
    CHECK(valueOnce(h, "(sqrt -4)") == byRuntime<QString>(h, "+nan.0", "+2i"));
    // exact->inexact and exact are not provided by Biwa.
    const QString toInexact = valueOnce(h, "(exact->inexact 1/3)");
    if (h.name == QLatin1String("gambit")) {
        CHECK(toInexact == ".3333333333333333");
        CHECK(valueOnce(h, "(exact (floor 2.5))") == "2");
    } else {
        CHECK(toInexact.startsWith("ERR "));
        CHECK(isUnbound(toInexact));
    }
}

// ---- 6. Emoji indexing --------------------------------------------------------------------

TEST_CASE("parity: strings with an emoji", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const QString emoji = QString::fromUtf8("\xF0\x9F\x98\x80");
    // Biwa counts UTF-16 units (2); Gambit counts code points (1).
    CHECK(valueOnce(h, QStringLiteral("(string-length \"") + emoji + QStringLiteral("\")"))
          == byRuntime<QString>(h, "2", "1"));
    // string-ref at index 1 of "a<emoji>b": Gambit gives the emoji, Biwa half a surrogate pair.
    // substring 1 2 likewise (Biwa: a lone surrogate, which does not survive the transport).
    const QString text = QStringLiteral("\"a") + emoji + QStringLiteral("b\"");
    CHECK(valueOnce(h, "(substring " + text + " 1 " + byRuntime<QString>(h, "3", "2") + ")")
          == QStringLiteral("\"") + emoji + QStringLiteral("\""));
    CHECK(valueOnce(h, "(string-length " + text + ")") == byRuntime<QString>(h, "4", "3"));
    // Biwa's lone surrogate does not survive the JSON transport, so only Gambit can be exact.
    const QString ref = valueOnce(h, "(string-ref " + text + " 1)");
    if (h.name == QLatin1String("gambit")) {
        CHECK(ref == QStringLiteral("#\\") + emoji);
    } else {
        CHECK(ref != QStringLiteral("#\\") + emoji);
    }
}

TEST_CASE("parity: replace-selection round-trips an emoji selection", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const QString selection = QString::fromUtf8("x \xF0\x9F\x98\x80 y\n\xF0\x9F\x91\x8D");
    const RunOutcome outcome = runSource(
        h, "(define-command \"c\" (lambda () (replace-selection (selection))))\n", selection);
    INFO(outcome.diagnostics.toStdString());
    REQUIRE(outcome.ok());
    CHECK(outcome.result->kind == ResultKind::ReplaceSelection);
    CHECK(outcome.result->text == selection);
}

// ---- 7. Source locations ------------------------------------------------------------------

TEST_CASE("parity: a runtime error in a command reports its line", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    // The failing call is on line 3, inside the command body.
    const RunOutcome outcome = runSource(
        h, "(define (boom)\n"
           "  (display \"x\")\n"
           "  (car '()))\n"
           "(define-command \"c\" (lambda () (boom)))\n");
    REQUIRE_FALSE(outcome.ok());
    CHECK(outcome.error->code == codes::kSchemeError);
    INFO(outcome.error->message.toStdString());
    // Commands run after the source has loaded; each runtime still reports a line from the
    // source (Biwa: the line of the failing procedure's definition; Gambit: the line of the
    // define-command form that registered the command).
    CHECK(outcome.error->line > 0);
}

TEST_CASE("parity: a top-level error in a command source reports its line", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runSource(h, "(define a 1)\n(define b 2)\n(car '())\n");
    REQUIRE_FALSE(outcome.ok());
    CHECK(outcome.error->code == codes::kSchemeError);
    CHECK(outcome.error->line == 3);
}

TEST_CASE("parity: a REPL error in a multi-line cell reports the form's line",
          "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const ReplReply r = evalOnce(h, "(define a 1)\n(define b 2)\n(car '())\n(define c 3)");
    REQUIRE(r.error.has_value());
    CHECK(r.error->code == codes::kSchemeError);
    CHECK(r.error->line == 3);
}

// ---- 8. Evaluation error vs session loss --------------------------------------------------

TEST_CASE("parity: a Scheme error leaves the session usable", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const auto session = newSession(h);
    CHECK(replEval(*session, "(define kept 41)").ok());
    CHECK(errorCode(replEval(*session, "(car '())")) == codes::kSchemeError);
    CHECK(valueOf(replEval(*session, "(+ kept 1)")) == "42");
}

TEST_CASE("parity: a timeout ends the session and the next evaluation starts fresh",
          "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const auto session = newSession(h);
    CHECK(replEval(*session, "(define kept 1)").ok());
    QStringList ended;
    QObject::connect(session.get(), &SchemeReplSession::ended, session.get(),
                     [&](const QString& code) { ended << code; });
    const ReplReply slow = replEval(*session, "(let loop () (loop))", 500);
    CHECK(errorCode(slow) == codes::kTimeout);
    REQUIRE(ended.size() == 1);
    CHECK(ended.first() == codes::kTimeout);
    // Definitions are gone: a new helper serves the next evaluation.
    const ReplReply after = replEval(*session, "kept");
    REQUIRE(after.error.has_value());
    CHECK(isUnbound(after.error->message));
    CHECK(valueOf(replEval(*session, "(+ 1 1)")) == "2");
}

// ---- 9. Command bindings stay out of cells ------------------------------------------------

TEST_CASE("parity: command bindings are unbound in cells", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    for (const char* form : {"(define-command \"a\" (lambda () 1))", "(selection)",
                             "(replace-selection \"x\")", "(message \"x\")"}) {
        INFO(form);
        const ReplReply r = evalOnce(h, QString::fromLatin1(form));
        REQUIRE(r.error.has_value());
        CHECK(errorCode(r) == codes::kSchemeError);
        CHECK(isUnbound(r.error->message));
    }
}

// ---- 10. help and print -------------------------------------------------------------------

TEST_CASE("parity: (help) lists the allowed names", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const ReplReply r = evalOnce(h, "(help)");
    REQUIRE(r.ok());
    // Biwa lists its allowlist; Gambit lists Zinc's additions and points to the Gambit manual.
    CHECK(r.output.contains(byRuntime<QString>(h, "car", "print")));
    CHECK(r.output.contains(QLatin1String("Zinc Scheme REPL")));
    const ReplReply one = evalOnce(h, "(help 'car)");
    REQUIRE(one.ok());
    CHECK(one.output.contains(QLatin1String("car")));
}

TEST_CASE("parity: print displays its arguments then a newline", "[extensions][parity]") {
    FOR_EACH_HELPER(h);
    const ReplReply r = evalOnce(h, "(print 1 \"x\" 'y)");
    REQUIRE(r.ok());
    CHECK(r.output == "1xy\n");
    CHECK_FALSE(r.value.has_value());
}

// ---- 11. Host access: Gambit has full access, Biwa is contained -------------------------------

TEST_CASE("parity: files, processes and network are denied in Biwa and open in Gambit",
          "[extensions][parity][access]") {
    FOR_EACH_HELPER(h);
    const bool gambit = h.name == QLatin1String("gambit");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("probe.txt");

    const ReplReply write = evalOnce(
        h, QStringLiteral("(call-with-output-file \"%1\" (lambda (p) (write-string \"x\" p)))").arg(path));
    CHECK(write.ok() == gambit);
    CHECK(QFile::exists(path) == gambit);
    if (!gambit) {
        REQUIRE(write.error.has_value());
        CHECK(isUnbound(write.error->message));
    }

    const QString shell = valueOnce(h, "(shell-command \"echo hi\" #t)");
    if (gambit) {
#if defined(Q_OS_WIN)
        CHECK(shell == "(0 . \"hi\\r\\n\")");  // cmd.exe line ending
#else
        CHECK(shell == "(0 . \"hi\\n\")");
#endif
    } else {
        CHECK(shell.startsWith("ERR "));
        CHECK(isUnbound(shell));
    }

    const QString tcp = valueOnce(h, "(open-tcp-client 1)");
    // Gambit gets as far as the connection attempt (the tests' own TCP case covers success).
    if (!gambit) {
        CHECK(tcp.startsWith("ERR "));
        CHECK(isUnbound(tcp));
    }
}

// ---- Declarative UI (plan/desktop-extensions.md): same data from both runtimes -----------------

namespace {

RunRequest uiRequest(const QString& command, const QString& selection, const QJsonObject& dialog = {}) {
    RunRequest request = fixtureRequest("packages/ui-demo", command, selection);
    request.input = buildCommandInput(command, request.capabilities, selection, dialog);
    request.timeoutMs = 10000;
    return request;
}

QJsonObject obj(const char* json) {
    return QJsonDocument::fromJson(QByteArray(json)).object();
}

const QStringList kUiCaps{kCapUiDialog, kCapUiPanel, kCapUiStatusBar};

RunOutcome runUiSource(const Helper& h, const QString& body, const QStringList& caps = kUiCaps,
                       const QJsonObject& dialog = {}) {
    RunRequest request = sourceRequest("(define-command \"c\" (lambda () " + body + "))", "c", caps, "sel");
    request.input = buildCommandInput("c", caps, "sel", dialog);
    request.timeoutMs = 5000;
    return runRequest(h, request);
}

}  // namespace

TEST_CASE("parity: ui-demo stats returns a panel and a status item", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runRequest(h, uiRequest("stats", "one two  three\nfour"));
    INFO((outcome.error ? outcome.error->message.toStdString() : std::string()));
    REQUIRE(outcome.ok());
    REQUIRE(outcome.result->kind == ResultKind::Effects);
    const QList<CommandResult> parts = resultParts(*outcome.result);
    REQUIRE(parts.size() == 2);
    CHECK(parts[0].payload
          == obj(R"j({"kind":"updatePanel","panel":"stats","content":[
                {"type":"heading","text":"Selection"},
                {"type":"table","columns":["Metric","Value"],
                 "rows":[["Words","3"],["Lines","2"],["Characters","19"]]},
                {"type":"button","label":"Reset","command":"reset"}]})j"));
    CHECK(parts[1].payload == obj(R"j({"kind":"setStatus","item":"words","text":"Words: 3"})j"));
}

TEST_CASE("parity: ui-demo shout asks in a dialog, then replaces on submit", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    const RunOutcome first = runRequest(h, uiRequest("shout", "hello"));
    REQUIRE(first.ok());
    REQUIRE(first.result->kind == ResultKind::ShowDialog);
    CHECK(first.result->payload
          == obj(R"j({"kind":"showDialog","title":"Shout",
                "elements":[{"type":"text","text":"Add a suffix to the selected text."},
                            {"type":"input","id":"suffix","label":"Suffix","default":"!"},
                            {"type":"checkbox","id":"upper","label":"Uppercase","default":true}],
                "buttons":[{"id":"go","label":"Shout"}]})j"));

    const auto answer = buildDialogInput(first.result->payload, "go", obj(R"j({"suffix":"?","upper":true})j"));
    REQUIRE(answer.is_ok());
    const RunOutcome second = runRequest(h, uiRequest("shout", "hello", answer.unwrap()));
    REQUIRE(second.ok());
    CHECK(*second.result == CommandResult{ResultKind::ReplaceSelection, "HELLO?", {}});

    const auto lower = buildDialogInput(first.result->payload, "go", obj(R"j({"suffix":"","upper":false})j"));
    const RunOutcome third = runRequest(h, uiRequest("shout", "Hello", lower.unwrap()));
    REQUIRE(third.ok());
    CHECK(third.result->text == "Hello");
}

TEST_CASE("parity: dialog values keep every character", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    const QString tricky = QStringLiteral("é\n\"q\"\\ ;|\t😀 \x01");
    const QJsonObject dialog{{"button", "go"}, {"values", QJsonObject{{"t", tricky}, {"b", true}, {"e", ""}}}};
    const RunOutcome outcome = runUiSource(
        h, "(replace-selection (string-append (dialog-value 't) (if (dialog-value 'b) \"Y\" \"N\") "
           "\"[\" (dialog-value 'e) \"]\"))",
        {kCapSelectionReplace}, dialog);
    REQUIRE(outcome.ok());
    CHECK(outcome.result->text == tricky + "Y[]");
}

TEST_CASE("parity: dialog accessors without a dialog answer", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runUiSource(
        h, "(message (if (or (dialog-input) (dialog-button) (dialog-value 'x)) \"some\" \"none\"))", {});
    REQUIRE(outcome.ok());
    CHECK(outcome.result->text == "none");
    const RunOutcome withAnswer = runUiSource(
        h, "(message (string-append (symbol->string (dialog-button)) \":\" (number->string (length (dialog-input)))))",
        {}, QJsonObject{{"button", "go"}, {"values", QJsonObject{{"a", "1"}, {"b", false}}}});
    REQUIRE(withAnswer.ok());
    CHECK(withAnswer.result->text == "go:2");
}

TEST_CASE("parity: text in UI elements is data and is escaped on the wire", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runUiSource(
        h, "(update-panel 'p (ui-code \"a\\tb \\\"q\\\" \\\\ <b>x</b> é\") (ui-list '()) (ui-table '(\"c\") '()))");
    REQUIRE(outcome.ok());
    CHECK(outcome.result->payload
          == obj(R"j({"kind":"updatePanel","panel":"p","content":[
                {"type":"code","text":"a\tb \"q\" \\ <b>x</b> é"},
                {"type":"list","items":[]},
                {"type":"table","columns":["c"],"rows":[]}]})j"));
}

TEST_CASE("parity: element lists and strings as ids", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    const RunOutcome outcome = runUiSource(
        h, "(show-dialog \"T\" (list (ui-text \"a\") (ui-textarea \"n\" \"Notes\")) "
           "(ui-choice 'c \"C\" '(\"x\" \"y\") \"y\") (ui-checkbox 'k \"K\") (ui-submit \"Go\" 'go) (ui-submit \"No\" \"no\"))");
    REQUIRE(outcome.ok());
    CHECK(outcome.result->payload
          == obj(R"j({"kind":"showDialog","title":"T","elements":[
                {"type":"text","text":"a"},
                {"type":"input","id":"n","label":"Notes","multiline":true},
                {"type":"choice","id":"c","label":"C","options":["x","y"],"default":"y"},
                {"type":"checkbox","id":"k","label":"K"}],
                "buttons":[{"id":"go","label":"Go"},{"id":"no","label":"No"}]})j"));
    // No ui-submit: Zinc's default OK button.
    const RunOutcome plain = runUiSource(h, "(show-dialog \"T\" (ui-text \"a\"))");
    REQUIRE(plain.ok());
    CHECK(plain.result->payload.value("buttons").toArray().first().toObject().value("id") == "ok");
}

TEST_CASE("parity: UI procedures need their capability and the right elements", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    for (const QString& body : {QStringLiteral("(show-dialog \"T\" (ui-text \"a\"))"),
                                QStringLiteral("(update-panel 'p (ui-text \"a\"))"),
                                QStringLiteral("(set-status 's \"x\")")}) {
        INFO(body.toStdString());
        const RunOutcome denied = runUiSource(h, body, {});
        REQUIRE_FALSE(denied.ok());
        CHECK(denied.error->code == codes::kCapabilityDenied);
    }
    // An element that does not belong, or a non-element, is an ordinary Scheme error.
    for (const QString& body : {QStringLiteral("(show-dialog \"T\" (ui-heading \"a\"))"),
                                QStringLiteral("(update-panel 'p (ui-input 'i \"I\"))"),
                                QStringLiteral("(update-panel 'p \"text\")"),
                                QStringLiteral("(ui-text 5)"),
                                QStringLiteral("(effects \"x\")"),
                                QStringLiteral("(ui-choice 'c \"C\" \"notalist\")")}) {
        INFO(body.toStdString());
        const RunOutcome bad = runUiSource(h, body);
        REQUIRE_FALSE(bad.ok());
        CHECK(bad.error->code == codes::kSchemeError);
    }
}

TEST_CASE("parity: the host rejects UI data the runtime could not check", "[extensions][parity][ui]") {
    FOR_EACH_HELPER(h);
    // The runtimes pass data through; the host's strict parser has the last word.
    const RunOutcome tooMany = runUiSource(
        h, "(set-status 's (make-string 300 #\\x))");
    REQUIRE_FALSE(tooMany.ok());
    CHECK(tooMany.error->code == codes::kMalformedResult);
    const RunOutcome badId = runUiSource(h, "(set-status 'Bad_Id \"x\")");
    REQUIRE_FALSE(badId.ok());
    CHECK(badId.error->code == codes::kMalformedResult);
}
