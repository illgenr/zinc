// Tests of the experimental Gambit-backed helper (zinc-extension-host-gambit, built with
// -DZINC_GAMBIT_HELPER=ON). Gambit has one runtime per process, so nothing here runs Scheme
// in-process: every case drives the helper as a subprocess through ExtensionHostClient
// (one-shot) or SchemeReplSession (--repl), exactly as the app drives the Biwa helper.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

const QStringList kReadWrite{kCapSelectionRead, kCapSelectionReplace};

RunOutcome waitFor(const RunRequest& request, int maxMs = 30000) {
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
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

RunOutcome runSource(const QString& source, const QStringList& caps = kReadWrite,
                     const QString& selection = {}, int timeoutMs = 5000) {
    RunRequest request = sourceRequest(source, "c", caps, selection);
    request.timeoutMs = timeoutMs;
    return waitFor(request);
}

QString errorCode(const RunOutcome& outcome) {
    return outcome.error ? outcome.error->code : QString();
}

QString diag(const RunOutcome& outcome) {
    return (outcome.error ? outcome.error->message : QString()) + QStringLiteral(" | ")
           + outcome.diagnostics;
}

QString codeOf(const ReplReply& reply) {
    return reply.error ? reply.error->code : QString();
}

ReplReply replWait(SchemeReplSession& session, const QString& source, int timeoutMs = 5000) {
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

void useGambitRepl(SchemeReplSession& session) {
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    session.setKillGraceMs(1000);
}

}  // namespace

TEST_CASE("gambit helper runs both reference commands", "[extensions][gambit]") {
    const RunOutcome sort = waitFor(fixtureRequest("packages/sort-lines", "sort", "pear\napple"));
    INFO(diag(sort).toStdString());
    REQUIRE(sort.ok());
    REQUIRE(sort.result->kind == ResultKind::ReplaceSelection);
    CHECK(sort.result->text == readFixtureObject("protocol/sort-result.json").value("text").toString());

    const RunOutcome count = waitFor(fixtureRequest("packages/word-count", "count", "two words"));
    INFO(diag(count).toStdString());
    REQUIRE(count.ok());
    CHECK(count.result
          == CommandResult{ResultKind::Message,
                           readFixtureObject("protocol/count-result.json").value("text").toString()});
}

TEST_CASE("gambit reference commands match the protocol fixtures for their inputs",
          "[extensions][gambit]") {
    const QString sortInput = readFixtureObject("protocol/sort-input.json").value("selection").toString();
    const RunOutcome sort = waitFor(fixtureRequest("packages/sort-lines", "sort", sortInput));
    REQUIRE(sort.ok());
    CHECK(sort.result->text == readFixtureObject("protocol/sort-result.json").value("text").toString());

    const QString countInput = readFixtureObject("protocol/count-input.json").value("selection").toString();
    const RunOutcome count = waitFor(fixtureRequest("packages/word-count", "count", countInput));
    REQUIRE(count.ok());
    CHECK(count.result->text == readFixtureObject("protocol/count-result.json").value("text").toString());
}

TEST_CASE("gambit reference commands handle edge cases", "[extensions][gambit]") {
    const auto sorted = [](const QString& selection) {
        const RunOutcome o = waitFor(fixtureRequest("packages/sort-lines", "sort", selection));
        INFO(diag(o).toStdString());
        REQUIRE(o.ok());
        return o.result->text;
    };
    CHECK(sorted("") == "");
    CHECK(sorted("b\na\n") == "a\nb\n");
    CHECK(sorted("😀b\n😀a") == "😀a\n😀b");
    const RunOutcome counted = waitFor(fixtureRequest("packages/word-count", "count", "日本語 テキスト\n😀 three"));
    REQUIRE(counted.ok());
    CHECK(counted.result->text == "4 words");
}

TEST_CASE("gambit enforces capabilities", "[extensions][gambit]") {
    const QString readSel = "(define-command \"c\" (lambda () (message (selection))))";
    const RunOutcome denied = runSource(readSel, {});
    CHECK(errorCode(denied) == codes::kCapabilityDenied);
    const RunOutcome allowed = runSource(readSel, {kCapSelectionRead}, "hello");
    REQUIRE(allowed.ok());
    CHECK(allowed.result->text == "hello");
    CHECK(errorCode(runSource("(define-command \"c\" (lambda () (replace-selection \"x\")))",
                              {kCapSelectionRead}))
          == codes::kCapabilityDenied);
}

TEST_CASE("gambit reports unknown commands and invalid results", "[extensions][gambit]") {
    CHECK(errorCode(runSource("(define x 1)")) == codes::kUnknownCommand);
    CHECK(errorCode(runSource("(define-command \"c\" (lambda () \"plain string\"))"))
          == codes::kInvalidResult);
    const RunOutcome name = runSource("(define-command \"c\" (lambda () (message (command-name))))", {});
    REQUIRE(name.ok());
    CHECK(name.result->text == "c");
    CHECK(runSource("(define-command \"c\" (lambda () (message \"a\")))"
                    "(define-command \"c\" (lambda () (message \"b\")))")
              .error->code
          == codes::kSchemeError);
}

TEST_CASE("gambit reports Scheme errors with their message and line", "[extensions][gambit]") {
    const RunOutcome raised = runSource("(define-command \"c\" (lambda () (error \"bad input\" 42)))");
    REQUIRE(errorCode(raised) == codes::kSchemeError);
    CHECK(raised.error->message.contains("bad input"));
    CHECK(raised.error->message.contains("42"));

    const RunOutcome unbound = runSource(";; header\n(define x 1)\n\n  (undefined-proc x)\n");
    REQUIRE(errorCode(unbound) == codes::kSchemeError);
    CHECK(unbound.error->file == "main.scm");
    CHECK(unbound.error->line == 4);
    CHECK(unbound.error->message.contains("undefined-proc"));
}

TEST_CASE("gambit reports syntax errors with the line of the failing form", "[extensions][gambit]") {
    const RunOutcome syntax =
        runSource("(define x 1)\n\n(define-command \"c\"\n  (lambda ()\n    (message \"x\")");
    REQUIRE(errorCode(syntax) == codes::kSyntaxError);
    CHECK(syntax.error->file == "main.scm");
    CHECK(syntax.error->line == 3);
    CHECK(errorCode(runSource("(define x 1))")) == codes::kSyntaxError);
}

TEST_CASE("gambit keeps display output in the log and stdout framing intact",
          "[extensions][gambit]") {
    const RunOutcome logged = runSource(
        "(define-command \"c\" (lambda () (display \"debug \") (write 42) (print \" p\") (message \"ok\")))");
    INFO(diag(logged).toStdString());
    REQUIRE(logged.ok());
    CHECK(logged.log == "debug 42 p\n");
    CHECK(logged.result->text == "ok");

    const RunOutcome flood = runSource(
        "(define-command \"c\" (lambda () (dotimes (i 20000) (display \"0123456789\")) (message \"ok\")))");
    INFO(diag(flood).toStdString());
    REQUIRE(flood.ok());
    CHECK(flood.log.toUtf8().size() <= limits::kMaxLogBytes);
    CHECK(flood.log.size() > 1000);

    // Output before an error is returned with the error.
    const RunOutcome failed = runSource("(display \"before\")\n(car 1)");
    REQUIRE(errorCode(failed) == codes::kSchemeError);
    CHECK(failed.log == "before");
}

TEST_CASE("gambit stops an infinite loop in a command", "[extensions][gambit][timeout]") {
    QElapsedTimer timer;
    timer.start();
    const RunOutcome nested = runSource(
        "(define-command \"c\" (lambda () (let loop () (loop))))", {}, {}, 400);
    CHECK(errorCode(nested) == codes::kTimeout);
    CHECK(timer.elapsed() < 4000);

    timer.restart();
    const RunOutcome topLevel = runSource("(let loop () (loop))", {}, {}, 400);
    CHECK(errorCode(topLevel) == codes::kTimeout);
    CHECK(timer.elapsed() < 4000);
}

TEST_CASE("gambit REPL keeps definitions and prints values", "[extensions][gambit][repl]") {
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply defined = replWait(session, "(define x 41)");
    INFO((defined.error ? defined.error->message : QString()).toStdString());
    REQUIRE(defined.ok());
    CHECK_FALSE(defined.value.has_value());
    const ReplReply sum = replWait(session, "(+ x 1)");
    REQUIRE(sum.ok());
    CHECK(sum.value == QStringLiteral("42"));

    const ReplReply shown = replWait(session, "(display \"r=\") (display x) (* x 2)");
    REQUIRE(shown.ok());
    CHECK(shown.output == QStringLiteral("r=41"));
    CHECK(shown.value == QStringLiteral("82"));
}

TEST_CASE("gambit REPL keeps output produced before an error", "[extensions][gambit][repl]") {
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply failed = replWait(session, "(display \"before\")\n(car 1)");
    REQUIRE(codeOf(failed) == codes::kSchemeError);
    CHECK(failed.output == QStringLiteral("before"));
    CHECK(failed.error->line == 2);
    // The session stays usable after an error.
    CHECK(replWait(session, "(+ 1 1)").value == QStringLiteral("2"));

    const ReplReply syntax = replWait(session, "(define y 1)\n(+ 1");
    CHECK(codeOf(syntax) == codes::kSyntaxError);
    CHECK(syntax.error->line == 2);
}

TEST_CASE("gambit REPL output and values are capped", "[extensions][gambit][repl]") {
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply flood = replWait(session, "(dotimes (i 5000) (display \"0123456789\")) 'done");
    REQUIRE(flood.ok());
    CHECK(flood.truncated);
    CHECK(flood.output.toUtf8().size() <= limits::kMaxReplOutputBytes);
    const ReplReply big = replWait(session, "(make-string 50000 #\\x)");
    REQUIRE(big.ok());
    CHECK(big.truncated);
    CHECK(big.value->toUtf8().size() <= limits::kMaxReplValueBytes);
}

TEST_CASE("gambit REPL timeout ends the session", "[extensions][gambit][repl][timeout]") {
    SchemeReplSession session;
    useGambitRepl(session);
    QStringList ended;
    QObject::connect(&session, &SchemeReplSession::ended,
                     [&](const QString& code) { ended.append(code); });
    REQUIRE(replWait(session, "(define x 1)").ok());
    QElapsedTimer timer;
    timer.start();
    const ReplReply looped = replWait(session, "(let loop () (loop))", 400);
    CHECK(timer.elapsed() < 4000);
    CHECK(codeOf(looped) == codes::kTimeout);
    REQUIRE(ended.size() == 1);
    CHECK(ended.at(0) == codes::kTimeout);
    CHECK_FALSE(session.isStarted());
    // The next evaluation starts a fresh helper: definitions are gone.
    CHECK(codeOf(replWait(session, "x")) == codes::kSchemeError);
}

TEST_CASE("gambit strings are Unicode code points, unlike Biwa's UTF-16 units",
          "[extensions][gambit][unicode]") {
    // Intentional difference: Biwa on QJSEngine reports 2 for one emoji, Gambit reports 1.
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply length = replWait(session, "(string-length \"😀\")");
    REQUIRE(length.ok());
    CHECK(length.value == QStringLiteral("1"));
    const ReplReply echoed = replWait(session, "(string-append \"é\" \"😀\")");
    REQUIRE(echoed.ok());
    CHECK(echoed.value == QStringLiteral("\"é😀\""));
}
