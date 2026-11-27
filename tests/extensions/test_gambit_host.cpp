// Tests of the experimental Gambit-backed helper (zinc-extension-host-gambit, built with
// -DZINC_GAMBIT_HELPER=ON). Gambit has one runtime per process, so nothing here runs Scheme
// in-process: every case drives the helper as a subprocess through ExtensionHostClient
// (one-shot) or SchemeReplSession (--repl), exactly as the app drives the Biwa helper.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QUuid>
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

// Denied: an unbound or "not allowed" error, or (for ## names) a reader rejection.
bool isDenied(const QString& result) {
    return (result.startsWith("ERR ")
            && (result.contains("Unbound variable") || result.contains("not allowed")))
           || result == QLatin1String("CODE syntax-error");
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

// ---- Containment (plan/gambit-scheme.md, phase 2) -------------------------------------------

TEST_CASE("gambit denies Gambit procedures that are not in the allowlist",
          "[extensions][gambit][containment]") {
    const QString expr = GENERATE(as<QString>{},
        "(load \"/etc/hostname\")", "(eval '(+ 1 2))", "(open-input-file \"/etc/passwd\")",
        "(open-output-file \"/tmp/zinc-gambit-x\")", "(with-output-to-file \"/tmp/zinc-gambit-x\" (lambda () 1))",
        "(shell-command \"true\")", "(open-process \"true\")", "(exit 3)", "(getenv \"HOME\")",
        "(current-directory)", "(delete-file \"/tmp/zinc-gambit-x\")", "(file-exists? \"/\")",
        "(thread-start! (make-thread (lambda () 1)))", "(make-thread (lambda () 1))",
        "(thread-sleep! 0.1)", "(interaction-environment)", "(##car '(1))", "(##sys-exit 3)",
        "(##exit)", "console-port", "(console-port)", "(serial-number->object 1)",
        "(object->serial-number car)", "(make-will 1 car)", "(procedure-name car)",
        "(##namespace (\"\" car))", "(current-input-port)", "(current-error-port)",
        "(read-all)", "(with-input-from-file \"/etc/passwd\" read)", "(open-tcp-client 80)",
        "(command-line)", "(gc)", "(system-version)", "(setenv \"A\" \"B\")",
        "(call-with-output-file \"/tmp/zinc-gambit-x\" car)", "(directory-files \".\")",
        "(##string->symbol \"x\")", "(##vector-ref (vector 1) 0)", "(eval-when (compile) 1)");
    INFO(expr.toStdString());
    const QString result = evalRepl(expr);
    CHECK(isDenied(result));
}

TEST_CASE("gambit denied operations never run", "[extensions][gambit][containment]") {
    const QString probe = QStringLiteral("/tmp/zinc-gambit-probe-") + QUuid::createUuid().toString(QUuid::Id128);
    const QStringList programs{
        QStringLiteral("(open-output-file \"%1\")"),
        QStringLiteral("(with-output-to-file \"%1\" (lambda () (display 1)))"),
        QStringLiteral("(call-with-output-file \"%1\" (lambda (p) 1))"),
        QStringLiteral("(shell-command \"touch %1\")"),
        QStringLiteral("(open-process (list path: \"touch\" arguments: (list \"%1\")))"),
        QStringLiteral("(load \"%1\")"),
        QStringLiteral("(##open-output-file \"%1\")"),
        QStringLiteral("(##shell-command \"touch %1\")"),
        QStringLiteral("(define (f) (open-output-file \"%1\")) (f)"),
        QStringLiteral("((string->symbol \"open-output-file\") \"%1\")"),
        QStringLiteral("(define-macro (m) '(shell-command \"touch %1\")) (m)"),
        QStringLiteral("(define-syntax m (syntax-rules () ((_) (shell-command \"touch %1\")))) (m)"),
    };
    for (const QString& program : programs) {
        INFO(program.arg(probe).toStdString());
        const QString result = evalRepl(program.arg(probe));
        CHECK((result.startsWith("ERR ") || result == QLatin1String("CODE syntax-error")));
        CHECK_FALSE(QFile::exists(probe));
    }
}

TEST_CASE("gambit denies Gambit special forms and ## names at compile time",
          "[extensions][gambit][containment]") {
    const QString expr = GENERATE(as<QString>{},
        "(import (gambit))", "(import (scheme base))", "(define-library (a) (export x) (begin (define x 1)))",
        "(include \"/etc/hostname\")", "(declare (extended-bindings))", "(c-declare \"int x;\")",
        "(c-lambda () int \"abort\")", "(namespace (\"a#\" x))", "(##define x 1)", "(##let () 1)",
        "(define-structure point x y)", "(define-type point x)", "(cond-expand (gambit 1))",
        "(quote ##car)", "(display '##x)", "(string->symbol \"##car\")", "(##car '(1))");
    INFO(expr.toStdString());
    const QString result = evalRepl(expr);
    if (expr.contains("string->symbol")) {
        CHECK((result == "\"##car\"" || result == "##car"));  // plain data; never resolvable
        return;
    }
    CHECK(isDenied(result));
}

TEST_CASE("gambit reader rejects unsafe objects as syntax errors", "[extensions][gambit][containment]") {
    const QString src = GENERATE(as<QString>{},
        "#!unbound", "#!optional", "(list #!unbound2)", "'#0=(a . #0#)", "#0=(1 . #0#)", "'(1 ##x)", "##car",
        "(quote #(1 ##car))");
    INFO(src.toStdString());
    CHECK(evalRepl(src).startsWith("CODE syntax-error"));
    // Read-time syntax without effects stays plain data.
    CHECK(evalRepl("'#,(foo 1)") == "(unsyntax (foo 1))");
    CHECK(evalRepl("(car '#[a])").startsWith("ERR Unbound variable"));
    CHECK(evalRepl("'#<<EOF\nhi\nEOF\n") == "\"hi\"");
}

TEST_CASE("gambit macros cannot reach Gambit's environment", "[extensions][gambit][containment]") {
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_) (load \"x\")))) (m)").startsWith("ERR Unbound"));
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_) (##car '(1))))) (m)") == "CODE syntax-error");
    // ## symbols built at run time are still unreachable
    CHECK(evalRepl("(define-macro (m) (list (string->symbol \"##car\") ''(1))) (m)").contains("not allowed"));
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_ x) x))) (m (open-input-file \"/etc/passwd\"))")
              .startsWith("ERR Unbound"));
    // A macro-introduced Gambit special form is denied too.
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_) (import (gambit))))) (m)").contains("not allowed"));
    // define-macro transformers run in the same evaluator.
    CHECK(evalRepl("(define-macro (m) (shell-command \"true\")) (m)").startsWith("ERR Unbound"));
    CHECK(evalRepl("(define-macro (m x) `(+ ,x 1)) (m 2)") == "3");
    // let-syntax and local macros resolve in our compiler as well.
    CHECK(evalRepl("(let-syntax ((m (syntax-rules () ((_ a) (load a))))) (m \"x\"))").startsWith("ERR Unbound"));
    CHECK(evalRepl("(let-syntax ((m (syntax-rules () ((_ a) (* a 2))))) (m 21))") == "42");
}

TEST_CASE("gambit denies reaching internals through indirection", "[extensions][gambit][containment]") {
    CHECK(evalRepl("((string->symbol \"load\") \"x\")").startsWith("ERR"));
    CHECK(evalRepl("(apply (string->symbol \"exit\") '())").startsWith("ERR"));
    // Errors give out only text, never the failing procedure or its arguments.
    const QString probe = QStringLiteral("(guard (e (#t (list (error-object? e) (error-object-message e) "
                                         "(error-object-irritants e)))) %1)");
    CHECK(evalRepl(probe.arg("(car 1)")).startsWith("(#t \"(Argument 1, pair) PAIR expected"));
    CHECK(evalRepl(probe.arg("(car 1)")).endsWith(" ())"));
    CHECK(evalRepl(probe.arg("(error \"boom\" 1 2)")) == "(#t \"boom\" (1 2))");
    CHECK(evalRepl(probe.arg("undefined-thing")) == "(#t \"Unbound variable:\" (undefined-thing))");
    CHECK(evalRepl("(with-exception-handler (lambda (e) 7) (lambda () (+ 1 (raise-continuable 'c))))") == "8");
    CHECK(evalRepl("(guard (e ((symbol? e) (list 'sym e))) (raise 'oops))") == "(sym oops)");
    CHECK(evalRepl("(guard (e ((string? e) e)) (raise 'x))") == "ERR uncaught exception: x");
    // No accessor for raw Gambit exceptions exists.
    CHECK(evalRepl("(guard (e (#t (type-exception-procedure e))) (car 1))").startsWith("ERR Unbound"));
    CHECK(evalRepl("(guard (e (#t (error-exception-parameters e))) (car 1))").startsWith("ERR Unbound"));
    // Ports: only string ports are accepted.
    CHECK(evalRepl("(display \"x\" 5)").startsWith("ERR display: only string ports"));
    CHECK(evalRepl("(newline (current-error-port))").startsWith("ERR Unbound"));
    CHECK(evalRepl("(write 1 (current-input-port))").startsWith("ERR Unbound"));
}

TEST_CASE("gambit writes only to the capture port", "[extensions][gambit][containment]") {
    // current-output-port gives the capture port, so this reaches the log, not the console.
    CHECK(evalReplOutput("(display \"a\" (current-output-port)) (newline (current-output-port))") == "a\n");
    CHECK(evalRepl("(let ((p (open-output-string))) (write 'x p) (display \" y\" p) (get-output-string p))")
          == "\"x y\"");
    // get-output-string is not destructive
    CHECK(evalRepl("(let ((p (open-output-string))) (write 1 p) (get-output-string p) (get-output-string p))")
          == "\"1\"");
    CHECK(evalRepl("(call-with-output-string (lambda (p) (display 42 p)))") == "\"42\"");
    CHECK(evalRepl("(with-output-to-string (lambda () (display \"inner\")))") == "\"inner\"");
    CHECK(evalRepl("(read-line (open-input-string \"ab\\ncd\"))") == "\"ab\"");
    CHECK(evalRepl("(read (open-input-string \"(1 2 #!unbound)\"))").startsWith("ERR"));
    CHECK(evalRepl("(read-from-string \"(a . b)\")") == "(a . b)");
    CHECK(evalRepl("(read)") == "#!eof");
    // The capture port's text cannot be taken back out.
    CHECK(evalRepl("(get-output-string (current-output-port))").startsWith("ERR get-output-string"));
}

TEST_CASE("gambit extension commands cannot reach the host either", "[extensions][gambit][containment]") {
    const RunOutcome o = runSource("(define-command \"c\" (lambda () (message (if (file-exists? \"/\") \"leak\" \"no\"))))");
    CHECK(errorCode(o) == codes::kSchemeError);
    CHECK(o.error->message.contains("Unbound variable: file-exists?"));
    const RunOutcome syntax = runSource("(import (gambit))\n(define-command \"c\" (lambda () (message \"x\")))");
    CHECK(errorCode(syntax) == codes::kSchemeError);
    CHECK(syntax.error->line == 1);
}

TEST_CASE("gambit command bindings stay out of REPL cells", "[extensions][gambit][containment]") {
    CHECK(evalRepl("(selection)").startsWith("ERR Unbound variable: selection"));
    CHECK(evalRepl("(message \"x\")").startsWith("ERR Unbound variable: message"));
    CHECK(evalRepl("(define-command \"c\" car)").startsWith("ERR Unbound variable: define-command"));
}

// ---- Language coverage of the restricted evaluator -------------------------------------------

TEST_CASE("gambit evaluator core forms", "[extensions][gambit][language]") {
    CHECK(evalRepl("(let loop ((i 0) (acc '())) (if (< i 3) (loop (+ i 1) (cons i acc)) acc))") == "(2 1 0)");
    CHECK(evalRepl("(let* ((a 1) (b (+ a 1))) (* a b))") == "2");
    CHECK(evalRepl("(letrec ((even? (lambda (n) (if (= n 0) #t (odd? (- n 1))))) (odd? (lambda (n) (if (= n 0) #f (even? (- n 1)))))) (even? 100))") == "#t");
    CHECK(evalRepl("(define (f . xs) xs) (f 1 2 3)") == "(1 2 3)");
    CHECK(evalRepl("(define (f a #!optional b) a) 1") == "CODE syntax-error");
    CHECK(evalRepl("(define ((adder a) b) (+ a b)) ((adder 1) 2)") == "3");
    CHECK(evalRepl("(define (f) (define a 1) (define (g) (+ a 1)) (g)) (f)") == "2");
    CHECK(evalRepl("(define x 1) (set! x (+ x 1)) x") == "2");
    CHECK(evalRepl("(set! undefined-var 1)").startsWith("ERR Unbound variable: undefined-var"));
    CHECK(evalRepl("(cond ((assv 2 '((1 . a) (2 . b))) => cdr) (else 'none))") == "b");
    CHECK(evalRepl("(case 3 ((1 2) 'low) ((3 4) 'mid) (else 'high))") == "mid");
    CHECK(evalRepl("(case 'x ((a) 1) (else => (lambda (v) v)))") == "x");
    CHECK(evalRepl("(list (and) (and 1 2) (or) (or #f 3) (when #t 1 2) (unless #f 3))") == "(#t 2 #f 3 2 3)");
    CHECK(evalRepl("(do ((i 0 (+ i 1)) (s 0 (+ s i))) ((= i 4) s))") == "6");
    CHECK(evalRepl("`(1 ,(+ 1 1) ,@(list 3 4) . 5)") == "(1 2 3 4 . 5)");
    CHECK(evalRepl("`#(1 ,(+ 1 1))") == "#(1 2)");
    CHECK(evalRepl("`(a `(b ,(c ,(+ 1 2))))") == "(a `(b ,(c 3)))");
    CHECK(evalRepl("(define f (case-lambda ((a) (list 'one a)) ((a b) (list 'two a b)) ((a . r) (list 'many a r)))) (list (f 1) (f 1 2) (f 1 2 3))")
          == "((one 1) (two 1 2) (many 1 (2 3)))");
    CHECK(evalRepl("(let-values (((a b) (values 1 2)) ((c) (values 3))) (list a b c))") == "(1 2 3)");
    CHECK(evalRepl("(let*-values (((a b) (values 1 2)) ((c) (values (+ a b)))) c)") == "3");
    CHECK(evalRepl("(define-values (q r) (floor/ 7 2)) (list q r)") == "(3 1)");
    CHECK(evalRepl("(define (f) (define-values (a . b) (values 1 2 3)) (list a b)) (f)") == "(1 (2 3))");
    CHECK(evalRepl("(receive (a . rest) (values 1 2 3) (list a rest))") == "(1 (2 3))");
    CHECK(evalRepl("(force (delay (+ 1 2)))") == "3");
    CHECK(evalRepl("(let ((n 0)) (define p (delay (begin (set! n (+ n 1)) n))) (force p) (force p) n)") == "1");
    CHECK(evalRepl("(force (make-promise 5))") == "5");
    CHECK(evalRepl("(define p (make-parameter 1)) (list (p) (parameterize ((p 2)) (p)) (p))") == "(1 2 1)");
    CHECK(evalRepl("(define p (make-parameter 1 (lambda (x) (* x 10)))) (parameterize ((p 2)) (p))") == "20");
    CHECK(evalRepl("(string-append \"a\" (number->string 1))") == "\"a1\"");
    CHECK(evalRepl("(dynamic-wind (lambda () (display \"in \")) (lambda () 'v) (lambda () (display \"out\")))") == "v");
    CHECK(evalReplOutput("(dynamic-wind (lambda () (display \"in \")) (lambda () 'v) (lambda () (display \"out\")))") == "in out");
    CHECK(evalRepl("(+ 1 (call/cc (lambda (k) (+ 10 (k 1)))))") == "2");
    CHECK(evalRepl("(call-with-current-continuation (lambda (k) (for-each (lambda (x) (if (> x 1) (k x))) '(1 2 3)) 'none))") == "2");
    CHECK(evalRepl("(define x 5) (define (f x) (set! x 6) x) (list (f 1) x)") == "(6 5)");
    CHECK(evalRepl("((lambda (a) a))").startsWith("ERR Wrong number of arguments"));
    CHECK(evalRepl("(1 2)").startsWith("ERR"));
    CHECK(evalRepl("(if)").startsWith("ERR ill-formed special form: if"));
    CHECK(evalRepl("if").startsWith("ERR Syntactic keyword"));
    CHECK(evalRepl("(letrec ((a b) (b 1)) a)").startsWith("ERR Variable used before"));
    CHECK(evalRepl("(let ((if list)) (if 1 2 3))") == "(1 2 3)");
    CHECK(evalRepl("(let ((list vector)) `(1 ,(+ 1 1)))") == "(1 2)");  // expansions are not captured
    CHECK(evalRepl("(define (when x) x) (when 5)") == "5");
}

TEST_CASE("gambit evaluator records, guard and syntax-rules", "[extensions][gambit][language]") {
    CHECK(evalRepl("(define-record-type point (make-point x y) point? (x point-x set-point-x!) (y point-y)) "
                   "(define p (make-point 1 2)) (set-point-x! p 10) (list (point? p) (point? 5) (point-x p) (point-y p))")
          == "(#t #f 10 2)");
    CHECK(evalRepl("(define-record-type a (mk-a x) a? (x a-x)) (define-record-type b (mk-b x) b? (x b-x)) (a-x (mk-b 1))")
              .startsWith("ERR record accessor: wrong record type"));
    CHECK(evalRepl("(define (f) (define-record-type r (mk) r?) (r? (mk))) (f)") == "#t");
    CHECK(evalRepl("(guard (e ((string? e) (list 'str e)) ((symbol? e) => (lambda (v) (list 'sym v)))) (raise 'boom))")
          == "(sym #t)");
    CHECK(evalRepl("(guard (e (else (list 'caught (error-object-message e) (error-object-irritants e)))) (error \"bad\" 1))")
          == "(caught \"bad\" (1))");
    CHECK(evalRepl("(guard (e ((string? e) e)) 'fine)") == "fine");
    CHECK(evalRepl("(guard (e ((string? e) 'inner)) (guard (e2 ((number? e2) 'num)) (raise \"s\")))") == "inner");
    CHECK(evalRepl("(define-syntax my-or (syntax-rules () ((_) #f) ((_ e) e) ((_ e r ...) (let ((t e)) (if t t (my-or r ...)))))) "
                   "(list (my-or) (my-or 1) (my-or #f 2))") == "(#f 1 2)");
    CHECK(evalRepl("(define-syntax swap! (syntax-rules () ((_ a b) (let ((tmp a)) (set! a b) (set! b tmp))))) "
                   "(define x 1) (define y 2) (swap! x y) (list x y)") == "(2 1)");
    CHECK(evalRepl("(define-syntax my-let* (syntax-rules () ((_ () body ...) (let () body ...)) "
                   "((_ ((n v) rest ...) body ...) (let ((n v)) (my-let* (rest ...) body ...))))) (my-let* ((a 1) (b (+ a 1))) (* a b))")
          == "2");
    CHECK(evalRepl("(define-syntax flat (syntax-rules () ((_ (a b ...) ...) '(a ... (b ...) ...)))) (flat (1 2 3) (4) (5 6))")
          == "(1 4 5 (2 3) () (6))");
    CHECK(evalRepl("(define-syntax lit (syntax-rules (=>) ((_ a => b) (cons a b)) ((_ a b c) 'no))) (list (lit 1 => 2) (lit 1 2 3))")
          == "((1 . 2) no)");
    CHECK(evalRepl("(define-syntax dot (syntax-rules () ((_ a . b) '(a b)))) (dot 1 2 3)") == "(1 (2 3))");
    CHECK(evalRepl("(define-syntax tail (syntax-rules () ((_ a ... z) 'z))) (tail 1 2 3)") == "3");
    CHECK(evalRepl("(define-syntax while (syntax-rules () ((_ c body ...) (let lp () (when c body ... (lp)))))) "
                   "(define i 0) (while (< i 3) (set! i (+ i 1))) i") == "3");
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_) 1))) (m 2)").startsWith("ERR no syntax-rules clause"));
    CHECK(evalRepl("(define (f) (define-syntax two (syntax-rules () ((_) 2))) (two)) (f)") == "2");
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_ x) x))) (define (m y) y) (m 7)") == "7");
    CHECK(evalRepl("(let ((x 1)) (dotimes (i 3) (inc! x)) x)") == "4");
}

TEST_CASE("gambit evaluator library", "[extensions][gambit][language]") {
    CHECK(evalRepl("(let ((h (make-hashtable equal-hash equal?))) (hashtable-set! h \"a\" 1) "
                   "(list (hashtable-ref h \"a\" 0) (hashtable-ref h \"b\" 0) (hashtable-contains? h \"a\") (hashtable-size h)))")
          == "(1 0 #t 1)");
    CHECK(evalRepl("(let ((h (make-eqv-hashtable))) (hashtable-update! h 1 (lambda (v) (+ v 1)) 0) (hashtable-update! h 1 (lambda (v) (+ v 1)) 0) (hashtable-ref h 1 #f))")
          == "2");
    CHECK(evalRepl("(let ((h (make-eq-hashtable))) (hashtable-set! h 'a 1) (hashtable-delete! h 'a) (hashtable-keys h))") == "#()");
    CHECK(evalRepl("(list (string-split \"a,b,,c\" \",\") (string-join '(\"a\" \"b\") \"-\") (list-sort < '(3 1 2)))")
          == "((\"a\" \"b\" \"\" \"c\") \"a-b\" (1 2 3))");
    CHECK(evalRepl("(list (fold-left + 0 '(1 2 3)) (fold-right cons '() '(1 2)) (filter odd? '(1 2 3)) (iota 3) (exists even? '(1 2)) (for-all odd? '(1 3)))")
          == "(6 (1 2) (1 3) (0 1 2) #t #t)");
    CHECK(evalRepl("(list (remove 2 '(1 2 3)) (remp even? '(1 2 3)) (assoc 2 '((1 . a) (2 . b))) (list-index even? '(1 3 4)))")
          == "((1 3) (1 3) (2 . b) 2)");
    CHECK(evalRepl("(list (div 7 2) (mod -7 2) (div -7 -2) (exact->inexact 1/2))") == "(3 1 4 .5)");
    CHECK(evalRepl("(list (char-upcase #\\a) (string-upcase \"ab\") (string-length \"😀\"))") == "(#\\A \"AB\" 1)");
    CHECK(evalRepl("(vector-sort < (vector 3 1 2))") == "#(1 2 3)");
    CHECK(evalRepl("(write-to-string '(1 \"a\"))") == "\"(1 \\\"a\\\")\"");
    CHECK(evalRepl("(string->symbol \"load\")") == "load");
    CHECK(evalRepl("(list (string-index \"abc\" #\\b) (string-contains \"abc\" \"bc\"))") == "(1 1)");
    CHECK(evalReplOutput("(print \"a\" 1) (write \"s\") (write-string \"w\") (write-char #\\c) (newline)") == "a1\n\"s\"wc\n");
}

TEST_CASE("gambit help lists the allowlist", "[extensions][gambit][language]") {
    const QString overview = evalReplOutput("(help)");
    CHECK(overview.contains("Zinc Scheme REPL"));
    CHECK(overview.contains("Numbers:"));
    CHECK(overview.contains("Hashtables:"));
    CHECK(overview.contains(" car "));
    CHECK_FALSE(overview.contains("shell-command"));
    CHECK_FALSE(overview.contains("open-input-file"));
    CHECK(evalReplOutput("(help 'car)") == "car: built-in procedure (pairs and lists).\n");
    CHECK(evalReplOutput("(help 'if)") == "if: built-in syntax.\n");
    CHECK(evalReplOutput("(help 'load)").contains("not available in Zinc"));
    CHECK(evalReplOutput("(define (sq x) x) (help 'sq)") == "sq: procedure defined in this cell.\n");
}

TEST_CASE("gambit runs 10 million tail calls in constant space", "[extensions][gambit][language][timeout]") {
    QElapsedTimer timer;
    timer.start();
    CHECK(evalRepl("(let loop ((i 0)) (if (< i 10000000) (loop (+ i 1)) i))", 60000) == "10000000");
    CHECK(timer.elapsed() < 30000);
    // Tail calls through cond, and, or, when, case and apply stay in constant space too.
    CHECK(evalRepl("(define (f i) (cond ((>= i 3000000) i) (else (and #t (or #f (when #t (f (+ i 1)))))))) (f 0)", 60000) == "3000000");
    CHECK(evalRepl("(define (even2? n) (if (= n 0) #t (odd2? (- n 1)))) (define (odd2? n) (if (= n 0) #f (even2? (- n 1)))) (even2? 3000000)", 60000) == "#t");
}

TEST_CASE("gambit evaluator is interrupted by the deadline in every phase", "[extensions][gambit][timeout]") {
    CHECK(evalRepl("(define (f) (f)) (f)", 300).startsWith("CODE timeout"));
    CHECK(evalRepl("(dynamic-wind (lambda () 1) (lambda () (let loop () (loop))) (lambda () 2))", 300).startsWith("CODE timeout"));
    CHECK(evalRepl("(define-macro (m) (let loop () (loop))) (m)", 300).startsWith("CODE timeout"));
    CHECK(evalRepl("(define-syntax m (syntax-rules () ((_ a ...) (m a ... 1)))) (m 1)", 400).startsWith("CODE timeout")); 
}

TEST_CASE("gambit REPL definitions live in the Zinc environment", "[extensions][gambit][repl]") {
    SchemeReplSession session;
    useGambitRepl(session);
    REQUIRE(replWait(session, "(define (sq x) (* x x)) (define-syntax twice (syntax-rules () ((_ e) (begin e e))))").ok());
    CHECK(replWait(session, "(sq 7)").value == QStringLiteral("49"));
    CHECK(replWait(session, "(let ((n 0)) (twice (set! n (+ n 1))) n)").value == QStringLiteral("2"));
    // Redefining a builtin is fine and does not break expansions that use the original.
    REQUIRE(replWait(session, "(define (cons a b) 'mine)").ok());
    CHECK(replWait(session, "`(1 ,(sq 2))").value == QStringLiteral("(1 4)"));
    CHECK(replWait(session, "(cons 1 2)").value == QStringLiteral("mine"));
}
