// Tests of the experimental Gambit-backed helper (zinc-extension-host-gambit, built with
// -DZINC_GAMBIT_HELPER=ON). Gambit has one runtime per process, so nothing here runs Scheme
// in-process: every case drives the helper as a subprocess through ExtensionHostClient
// (one-shot) or SchemeReplSession (--repl), exactly as the app drives the Biwa helper.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QEventLoop>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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

// One REPL evaluation in a fresh helper: the written value on success, "ERR <message>" on a
// Scheme error, "CODE <code>" for other failures.
QString evalRepl(const QString& source, int timeoutMs = 5000) {
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply reply = replWait(session, source, timeoutMs);
    if (reply.error) {
        return reply.error->code == codes::kSchemeError ? QStringLiteral("ERR ") + reply.error->message
                                                         : QStringLiteral("CODE ") + reply.error->code;
    }
    return reply.value.value_or(QString());
}

// Output and value of a successful evaluation, "ERR <message>" otherwise.
QString evalReplOutput(const QString& source) {
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply reply = replWait(session, source);
    return reply.error ? QStringLiteral("ERR ") + reply.error->message : reply.output;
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
        "(define-command \"c\" (lambda () (let loop ((i 0)) (if (< i 20000) (begin (display \"0123456789\") (loop (+ i 1))))) (message \"ok\")))");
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
    const ReplReply flood = replWait(session, "(let loop ((i 0)) (if (< i 5000) (begin (display \"0123456789\") (loop (+ i 1))))) 'done");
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


// ---- Full access (plan/gambit-scheme.md, phase 2) ----------------------------------------------

TEST_CASE("gambit code can write and read files", "[extensions][gambit][fullaccess]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("probe.txt");
    CHECK(evalRepl(QStringLiteral("(call-with-output-file \"%1\" (lambda (p) (write-string \"hello file\" p)))"
                                  "(call-with-input-file \"%1\" read-line)").arg(path))
          == "\"hello file\"");
    QFile written(path);
    REQUIRE(written.open(QIODevice::ReadOnly));
    CHECK(written.readAll() == "hello file");
    written.close();  // Windows cannot delete a file that is still open
    CHECK(evalRepl(QStringLiteral("(file-exists? \"%1\")").arg(path)) == "#t");
    REQUIRE(evalRepl(QStringLiteral("(delete-file \"%1\")").arg(path)).startsWith("ERR") == false);
    CHECK_FALSE(QFile::exists(path));
}

TEST_CASE("gambit code can run shell commands", "[extensions][gambit][fullaccess]") {
#if defined(Q_OS_WIN)
    CHECK(evalRepl("(cdr (shell-command \"echo hi\" #t))") == "\"hi\\r\\n\"");  // cmd.exe line ending
#else
    CHECK(evalRepl("(cdr (shell-command \"echo hi\" #t))") == "\"hi\\n\"");
#endif
    // A command's own stdout cannot reach the frame channel.
    const RunOutcome o = runSource("(shell-command \"echo stray\")\n"
                                   "(define-command \"c\" (lambda () (message \"ok\")))");
    INFO(diag(o).toStdString());
    REQUIRE(o.ok());
    CHECK(o.result->text == "ok");
}

TEST_CASE("gambit code can open network connections", "[extensions][gambit][fullaccess]") {
    QTcpServer server;
    REQUIRE(server.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
        QTcpSocket* socket = server.nextPendingConnection();
        socket->write("hello net\n");
        socket->flush();
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    const QString source = QStringLiteral(
        "(let ((p (open-tcp-client (list server-address: \"127.0.0.1\" port-number: %1))))"
        "  (let ((line (read-line p))) (close-port p) line))").arg(server.serverPort());
    CHECK(evalRepl(source) == "\"hello net\"");
}

TEST_CASE("gambit code can import and use ## names, eval and syntax-rules",
          "[extensions][gambit][fullaccess]") {
    CHECK(evalRepl("(import (scheme base)) (+ 1 2)") == "3");
    CHECK(evalRepl("(import (srfi 1)) (fold + 0 '(1 2 3))") == "6");
    CHECK(evalRepl("(define-library (zinc-test lib) (export answer) (import (scheme base)) "
                   "(begin (define answer 42)))")
              .startsWith("ERR") == false);
    CHECK(evalRepl("(##car '(1 2))") == "1");
    CHECK(evalRepl("(eval '(+ 1 2))") == "3");
    // Gambit's own syntax-rules: works at top level (it is not hygienic there, as in gsi).
    CHECK(evalRepl("(define-syntax swap! (syntax-rules () ((_ a b) (let ((tmp a)) (set! a b) (set! b tmp))))) "
                   "(define x 1) (define y 2) (swap! x y) (list x y)")
          == "(2 1)");
    CHECK(evalRepl("(define-record-type point (make-point x y) point? (x point-x) (y point-y)) (point-x (make-point 3 4))")
          == "3");
}

TEST_CASE("gambit errors use Gambit's own text", "[extensions][gambit]") {
    CHECK(evalRepl("undefined-thing") == "ERR Unbound variable: undefined-thing");
    CHECK(evalRepl("(car 1)").startsWith("ERR (Argument 1, pair) PAIR expected"));
    CHECK(evalRepl("(error \"boom\" 1 2)") == "ERR boom 1 2");
    CHECK(evalRepl("(raise 'oops)") == "ERR uncaught exception: oops");
    CHECK(evalRepl("(guard (e (#t (error-object-message e))) (error \"bad\" 1))") == "\"bad\"");
}

TEST_CASE("gambit extension errors report the form's line", "[extensions][gambit]") {
    const RunOutcome o = runSource("(define a 1)\n\n;; comment\n(car a)\n(define b 2)\n");
    REQUIRE(errorCode(o) == codes::kSchemeError);
    CHECK(o.error->line == 4);
    CHECK(o.error->message.startsWith("(Argument 1, pair) PAIR expected"));
    // An error inside a command reports the line of its define-command.
    const RunOutcome inCommand = runSource("(define x 1)\n(define-command \"c\"\n  (lambda () (car x)))\n");
    REQUIRE(errorCode(inCommand) == codes::kSchemeError);
    CHECK(inCommand.error->line == 2);
}

TEST_CASE("gambit command bindings stay out of REPL cells", "[extensions][gambit]") {
    CHECK(evalRepl("(selection)").startsWith("ERR Unbound variable: selection"));
    CHECK(evalRepl("(message \"x\")").startsWith("ERR Unbound variable: message"));
    CHECK(evalRepl("(define-command \"c\" car)").startsWith("ERR Unbound variable: define-command"));
}

TEST_CASE("gambit help lists Zinc's additions and points to the manual", "[extensions][gambit]") {
    const QString overview = evalReplOutput("(help)");
    CHECK(overview.contains("print"));
    CHECK(overview.contains("help"));
    CHECK(overview.contains("https://gambitscheme.org/latest/manual/"));
    CHECK_FALSE(overview.contains("define-command"));
    CHECK(evalReplOutput("(help 'print)").contains("newline"));
    CHECK(evalReplOutput("(help 'car)").contains("Gambit manual"));
    CHECK(evalReplOutput("(help 'message)").contains("Gambit manual"));
    CHECK(evalReplOutput("(print 1 \"x\" 'y)") == "1xy\n");
    const RunOutcome o = runSource("(print (quote hi))\n(define-command \"c\" (lambda () (message \"ok\")))");
    REQUIRE(o.ok());
    CHECK(o.log == "hi\n");
}

TEST_CASE("gambit runs 10 million tail calls in constant space", "[extensions][gambit][timeout]") {
    QElapsedTimer timer;
    timer.start();
    CHECK(evalRepl("(let loop ((i 0)) (if (< i 10000000) (loop (+ i 1)) i))", 60000) == "10000000");
    CHECK(timer.elapsed() < 30000);
}

TEST_CASE("gambit evaluation is interrupted by the deadline", "[extensions][gambit][timeout]") {
    CHECK(evalRepl("(define (f) (f)) (f)", 300).startsWith("CODE timeout"));
    CHECK(evalRepl("(dynamic-wind (lambda () 1) (lambda () (let loop () (loop))) (lambda () 2))", 300)
              .startsWith("CODE timeout"));
}

TEST_CASE("gambit heap exhaustion ends the session", "[extensions][gambit][repl]") {
    // The deadline is far beyond the time the allocation needs, so exhaustion always wins.
    qputenv("ZINC_EXTENSION_MEMORY_MB", "128");
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply r = replWait(session,
        "(let loop ((acc '())) (loop (cons (make-vector 100000 0) acc)))", 60000);
    qunsetenv("ZINC_EXTENSION_MEMORY_MB");
    REQUIRE(r.error.has_value());
    INFO(r.error->message.toStdString());
    CHECK(r.error->code == codes::kSchemeError);
    CHECK(r.error->message.contains("Heap overflow"));
    CHECK(r.error->message.contains("session has ended"));
}

TEST_CASE("gambit REPL definitions persist, including redefined builtins", "[extensions][gambit][repl]") {
    SchemeReplSession session;
    useGambitRepl(session);
    REQUIRE(replWait(session, "(define (sq x) (* x x)) (define-macro (twice e) `(begin ,e ,e))").ok());
    CHECK(replWait(session, "(sq 7)").value == QStringLiteral("49"));
    CHECK(replWait(session, "(let ((n 0)) (twice (set! n (+ n 1))) n)").value == QStringLiteral("2"));
}
