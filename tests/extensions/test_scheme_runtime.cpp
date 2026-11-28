// In-process tests of the Scheme runtime the helper runs (no QProcess).

#include "extensions/SchemeRuntime.hpp"
#include "fixtures.hpp"

#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

const QStringList kReadWrite{kCapSelectionRead, kCapSelectionReplace};

RunOutcome runInProcess(const RunRequest& request, SchemeRunStats* stats = nullptr) {
    return parseResponse(runSchemeRequest(request, stats), request.capabilities);
}

RunOutcome runSource(const QString& source, const QStringList& caps = kReadWrite,
                     const QString& selection = {}) {
    return runInProcess(sourceRequest(source, "c", caps, selection));
}

QString errorCode(const RunOutcome& outcome) {
    return outcome.error ? outcome.error->code : QString();
}

}  // namespace

TEST_CASE("reference commands produce the fixture results", "[extensions][runtime]") {
    SchemeRunStats stats;
    const RunOutcome sort = runInProcess(
        fixtureRequest("packages/sort-lines", "sort", "pear\napple"), &stats);
    INFO((sort.error ? sort.error->message : QString()).toStdString());
    REQUIRE(sort.ok());
    REQUIRE(sort.result == CommandResult{ResultKind::ReplaceSelection, "apple\npear"});
    WARN("runtime bootstrap " << stats.bootstrapMs << " ms, sort run " << stats.runMs << " ms");

    const RunOutcome count =
        runInProcess(fixtureRequest("packages/word-count", "count", "two words"));
    REQUIRE(count.ok());
    REQUIRE(count.result == CommandResult{ResultKind::Message, "2 words"});
}

TEST_CASE("reference commands handle edge cases", "[extensions][runtime]") {
    const auto sorted = [](const QString& selection) {
        const RunOutcome o = runInProcess(fixtureRequest("packages/sort-lines", "sort", selection));
        REQUIRE(o.ok());
        return o.result->text;
    };
    CHECK(sorted("") == "");
    CHECK(sorted("b\na\n") == "a\nb\n");
    CHECK(sorted("ü\nä\nz\nа") == "z\nä\nü\nа");  // code-unit order, not locale collation
    CHECK(sorted("😀b\n😀a") == "😀a\n😀b");

    const auto counted = [](const QString& selection) {
        const RunOutcome o = runInProcess(fixtureRequest("packages/word-count", "count", selection));
        REQUIRE(o.ok());
        return o.result->text;
    };
    CHECK(counted("") == "0 words");
    CHECK(counted("  one  ") == "1 word");
    CHECK(counted("日本語 テキスト\n😀 three") == "4 words");
}

TEST_CASE("extension code cannot reach JavaScript or the host", "[extensions][runtime][sandbox]") {
    const QString expr = GENERATE(as<QString>{},
        "(js-eval \"1\")", "(js-ref (js-obj) \"constructor\")", "(js-new \"Function\" \"\")",
        "(js-closure car)", "(.. \"x\")", "(load \"/etc/passwd\")", "(node-require \"fs\")",
        "(file-exists? \"/\")", "(command-line)", "(exit 1)", "(get-environment-variable \"HOME\")",
        "(eval '(+ 1 2) #f)", "(console-log 1)", "(sleep 1)", "(set-timer! car 1)",
        "(read)", "(current-input-port)", "(alist->js-obj '())", "(inspect! 1)");
    INFO(expr.toStdString());
    const RunOutcome outcome =
        runSource("(define-command \"c\" (lambda () " + expr + " (message \"reached\")))");
    REQUIRE_FALSE(outcome.ok());
    CHECK(errorCode(outcome) == codes::kSchemeError);
}

TEST_CASE("the engine exposes no Qt or host globals", "[extensions][runtime][sandbox]") {
    // Strings never reach JavaScript as code: a source that is valid JS but not Scheme
    // must fail to parse rather than run.
    const RunOutcome js = runSource("Qt.quit(); console.log('x')");
    REQUIRE_FALSE(js.ok());
}

TEST_CASE("source errors report file and line", "[extensions][runtime]") {
    const RunOutcome syntax =
        runSource("(define x 1)\n\n(define-command \"c\"\n  (lambda ()\n    (message \"x\")");
    REQUIRE(errorCode(syntax) == codes::kSyntaxError);
    CHECK(syntax.error->file == "main.scm");
    CHECK(syntax.error->line == 3);
    CHECK(runSource("(define x 1))").error->code == codes::kSyntaxError);

    const RunOutcome unbound = runSource(";; header\n(define x 1)\n\n  (undefined-proc x)\n");
    REQUIRE(errorCode(unbound) == codes::kSchemeError);
    CHECK(unbound.error->file == "main.scm");
    CHECK(unbound.error->line == 4);
    CHECK(unbound.error->message.contains("undefined-proc"));

    const RunOutcome raised = runSource("(define-command \"c\" (lambda () (error \"bad input\" 42)))");
    REQUIRE(errorCode(raised) == codes::kSchemeError);
    CHECK(raised.error->message.contains("bad input 42"));
}

TEST_CASE("errors while running a command report a definition line", "[extensions][runtime]") {
    const RunOutcome top = runSource("(define x 1)\n(display \"hi\")\n(car 5)\n");
    REQUIRE(errorCode(top) == codes::kSchemeError);
    CHECK(top.error->line == 3);
    CHECK(top.log == "hi");

    const RunOutcome inCommand = runSource(
        "(define x 1)\n\n(define-command \"c\"\n  (lambda ()\n    (error \"boom\")))");
    REQUIRE(errorCode(inCommand) == codes::kSchemeError);
    CHECK(inCommand.error->file == "main.scm");
    CHECK(inCommand.error->line == 3);

    const RunOutcome inHelper = runSource(
        "(define x 1)\n\n(define (helper n)\n  (car n))\n\n"
        "(define-command \"c\"\n  (lambda () (helper 5)))");
    REQUIRE(errorCode(inHelper) == codes::kSchemeError);
    CHECK(inHelper.error->line == 3);

    const RunOutcome afterOutput = runSource(
        "\n(define-command \"c\"\n  (lambda () (display \"before\") (error \"late\")))");
    REQUIRE(errorCode(afterOutput) == codes::kSchemeError);
    CHECK(afterOutput.error->line == 2);
    CHECK(afterOutput.log == "before");
}

TEST_CASE("command dispatch and results are checked", "[extensions][runtime]") {
    CHECK(errorCode(runSource("(define x 1)")) == codes::kUnknownCommand);
    CHECK(errorCode(runSource("(define-command \"c\" (lambda () \"plain string\"))"))
          == codes::kInvalidResult);
    CHECK(errorCode(runSource("(define-command \"c\" car)")) == codes::kSchemeError);
    CHECK(errorCode(runSource("(define-command \"c\" (lambda () (message \"a\")))"
                              "(define-command \"c\" (lambda () (message \"b\")))"))
          == codes::kSchemeError);

    const RunOutcome name =
        runSource("(define-command \"c\" (lambda () (message (command-name))))", {});
    REQUIRE(name.ok());
    CHECK(name.result->text == "c");
}

TEST_CASE("capabilities are enforced inside the runtime", "[extensions][runtime]") {
    const QString readSel = "(define-command \"c\" (lambda () (message (selection))))";
    CHECK(errorCode(runSource(readSel, {})) == codes::kCapabilityDenied);
    const RunOutcome allowed = runSource(readSel, {kCapSelectionRead}, "hello");
    REQUIRE(allowed.ok());
    CHECK(allowed.result->text == "hello");

    CHECK(errorCode(runSource("(define-command \"c\" (lambda () (replace-selection \"x\")))",
                              {kCapSelectionRead}))
          == codes::kCapabilityDenied);
}

TEST_CASE("display output is captured as a capped log", "[extensions][runtime]") {
    const RunOutcome logged = runSource(
        "(define-command \"c\" (lambda () (display \"debug \") (write 42) (message \"ok\")))");
    REQUIRE(logged.ok());
    CHECK(logged.log == "debug 42");

    const RunOutcome flood = runSource(
        "(define-command \"c\" (lambda () (dotimes (i 20000) (display \"0123456789\")) (message \"ok\")))");
    REQUIRE(flood.ok());
    CHECK(flood.log.toUtf8().size() <= limits::kMaxLogBytes);
}

TEST_CASE("deep tail recursion runs in constant stack", "[extensions][runtime]") {
    RunRequest request = sourceRequest(
        "(define (loop n acc) (if (= n 0) acc (loop (- n 1) (+ acc 1))))"
        "(define-command \"c\" (lambda () (message (number->string (loop 100000 0)))))",
        "c", {});
    request.timeoutMs = 30000;
    const RunOutcome outcome = runInProcess(request);
    REQUIRE(outcome.ok());
    CHECK(outcome.result->text == "100000");
}

TEST_CASE("sorting keeps Scheme semantics on the native fast path", "[extensions][runtime]") {
    const auto sortedWith = [](const QString& expr) {
        const RunOutcome o = runSource("(define-command \"c\" (lambda () (message (write-to-string "
                                       + expr + "))))", {});
        INFO(expr.toStdString());
        REQUIRE(o.ok());
        return o.result->text;
    };
    CHECK(sortedWith("(list-sort string<? '(\"b\" \"a\" \"c\"))") == "(\"a\" \"b\" \"c\")");
    CHECK(sortedWith("(list-sort string-ci<? '(\"b\" \"A\" \"a\"))") == "(\"A\" \"a\" \"b\")");
    CHECK(sortedWith("(list-sort > '(1 3 2))") == "(3 2 1)");
    CHECK(sortedWith("(vector-sort < (vector 3 1 2))") == "#(1 2 3)");
    CHECK(sortedWith("(let ((v (vector 3 1 2))) (vector-sort! < v) v)") == "#(1 2 3)");
    // Stable for equal keys, whether the comparator is built in or a Scheme closure.
    CHECK(sortedWith("(list-sort (lambda (a b) (< (car a) (car b))) '((1 . a) (0 . b) (1 . c) (0 . d)))")
          == "((0 . b) (0 . d) (1 . a) (1 . c))");
    CHECK(sortedWith("(list-sort char<? (string->list \"cab\"))") == "(#\\a #\\b #\\c)");

    CHECK(errorCode(runSource("(define-command \"c\" (lambda () (list-sort string<? '(1 2))))", {}))
          == codes::kSchemeError);
}

TEST_CASE("an infinite loop is interrupted at the timeout", "[extensions][runtime][timeout]") {
    RunRequest request = sourceRequest(
        "(define (spin) (spin)) (define-command \"c\" (lambda () (spin)))", "c", {});
    request.timeoutMs = 300;
    QElapsedTimer timer;
    timer.start();
    SchemeRunStats stats;
    const RunOutcome outcome = runInProcess(request, &stats);
    CHECK(errorCode(outcome) == codes::kTimeout);
    CHECK(stats.timedOut);
    CHECK(timer.elapsed() < 3000);

    // A loop at top level (while loading the source) is interrupted the same way.
    request.source = "(let loop () (loop))";
    CHECK(errorCode(runInProcess(request)) == codes::kTimeout);
}

TEST_CASE("selections near the size limit finish within the default timeout",
          "[extensions][runtime][perf]") {
    QString lines;
    for (int i = 0; lines.toUtf8().size() < limits::kMaxSelectionBytes - 64; ++i) {
        lines += QStringLiteral("line %1 été 😀\n").arg((i * 7919) % 100000);
    }
    lines.chop(lines.toUtf8().size() - (limits::kMaxSelectionBytes - 64));
    SchemeRunStats stats;
    const RunOutcome sort = runInProcess(fixtureRequest("packages/sort-lines", "sort", lines), &stats);
    INFO((sort.error ? sort.error->message : QString()).toStdString());
    REQUIRE(sort.ok());
    WARN("sort ~1 MiB: bootstrap " << stats.bootstrapMs << " ms, run " << stats.runMs << " ms");

    // Character-at-a-time Scheme loops are far slower (see src/extensions/RUNTIME_FINDINGS.md).
    const QString words = QString("word été ").repeated(4096);  // ~44 KiB
    const RunOutcome count = runInProcess(fixtureRequest("packages/word-count", "count", words), &stats);
    REQUIRE(count.ok());
    CHECK(count.result->text == "8192 words");
    WARN("word count ~44 KiB: run " << stats.runMs << " ms");
}

TEST_CASE("strings are UTF-16 code unit sequences", "[extensions][runtime][unicode]") {
    // Documented limitation of the BiwaScheme core: characters outside the BMP count as two.
    const RunOutcome o = runSource(
        "(define-command \"c\" (lambda () (message (number->string (string-length (selection))))))",
        {kCapSelectionRead}, QStringLiteral("é😀"));
    REQUIRE(o.ok());
    CHECK(o.result->text == "3");

    // Text passes through unchanged, including CRLF, NUL and astral characters.
    const QString text = QStringLiteral("a\r\nb\u0000c 日本 😀");
    const RunOutcome echo = runSource(
        "(define-command \"c\" (lambda () (replace-selection (selection))))",
        {kCapSelectionRead, kCapSelectionReplace}, text);
    REQUIRE(echo.ok());
    CHECK(echo.result->text == text);
}
