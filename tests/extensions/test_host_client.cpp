// End-to-end tests of ExtensionHostClient against the real helper and a misbehaving fake.

#include "extensions/ExtensionHostClient.hpp"
#include "fixtures.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <optional>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

RunOutcome waitFor(ExtensionHostClient& client, const RunRequest& request, int maxMs = 30000) {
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

void useRealHelper(ExtensionHostClient& client) {
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
}

QString errorCode(const RunOutcome& outcome) {
    return outcome.error ? outcome.error->code : QString();
}

struct FakeMode {
    explicit FakeMode(const char* mode) { qputenv("ZINC_FAKE_HOST_MODE", mode); }
    ~FakeMode() { qunsetenv("ZINC_FAKE_HOST_MODE"); }
};

RunRequest trivialRequest() {
    return sourceRequest("(define-command \"c\" (lambda () (message \"ok\")))", "c",
                         {kCapSelectionRead});
}

}  // namespace

TEST_CASE("the helper runs both reference commands", "[extensions][host]") {
    ExtensionHostClient client;
    useRealHelper(client);
    QElapsedTimer timer;
    timer.start();
    const RunOutcome sort =
        waitFor(client, fixtureRequest("packages/sort-lines", "sort", "pear\napple"));
    const qint64 sortMs = timer.restart();
    INFO((sort.error ? sort.error->message + " " + sort.diagnostics : QString()).toStdString());
    REQUIRE(sort.ok());
    REQUIRE(sort.result->kind == ResultKind::ReplaceSelection);
    REQUIRE(sort.result->text
            == readFixtureObject("protocol/sort-result.json").value("text").toString());

    const RunOutcome count =
        waitFor(client, fixtureRequest("packages/word-count", "count", "two words"));
    REQUIRE(count.ok());
    REQUIRE(count.result
            == CommandResult{ResultKind::Message,
                             readFixtureObject("protocol/count-result.json").value("text").toString()});
    WARN("helper round-trip: sort " << sortMs << " ms, count " << timer.elapsed() << " ms");
    REQUIRE(client.activeCount() == 0);
}

TEST_CASE("helper errors come back with their location", "[extensions][host]") {
    ExtensionHostClient client;
    useRealHelper(client);
    const RunOutcome outcome = waitFor(
        client, sourceRequest("(define x 1)\n(car x)", "c", {}));
    REQUIRE_FALSE(outcome.ok());
    CHECK(outcome.error->code == codes::kSchemeError);
    CHECK(outcome.error->line == 2);
}

TEST_CASE("a runaway command is killed while the event loop keeps running",
          "[extensions][host][timeout]") {
    ExtensionHostClient client;
    useRealHelper(client);
    client.setKillGraceMs(500);
    RunRequest request =
        sourceRequest("(define (spin) (spin)) (define-command \"c\" (lambda () (spin)))", "c", {});
    request.timeoutMs = 400;

    int ticks = 0;
    QTimer ticker;
    QObject::connect(&ticker, &QTimer::timeout, [&] { ++ticks; });
    ticker.start(20);
    QElapsedTimer timer;
    timer.start();
    const RunOutcome outcome = waitFor(client, request);
    ticker.stop();

    CHECK(errorCode(outcome) == codes::kTimeout);
    CHECK(timer.elapsed() < 3000);
    CHECK(ticks >= 10);  // the UI thread was not blocked while the helper spun
    CHECK(client.activeCount() == 0);
}

TEST_CASE("the host kills a helper that ignores its own timeout", "[extensions][host][timeout]") {
    FakeMode mode("hang");
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));
    client.setKillGraceMs(100);
    RunRequest request = trivialRequest();
    request.timeoutMs = 200;
    QElapsedTimer timer;
    timer.start();
    CHECK(errorCode(waitFor(client, request)) == codes::kTimeout);
    CHECK(timer.elapsed() < 3000);
}

TEST_CASE("cancel ends a run with no result", "[extensions][host]") {
    FakeMode mode("hang");
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));

    std::optional<RunOutcome> first;
    std::optional<RunOutcome> second;
    RunRequest request = trivialRequest();
    request.timeoutMs = 20000;
    const quint64 id = client.run(request, [&](const RunOutcome& o) { first = o; });
    RunRequest other = request;
    other.packageId = "org.example.other";
    client.run(other, [&](const RunOutcome& o) { second = o; });
    REQUIRE(client.activeCount() == 2);

    client.cancel(id);
    REQUIRE(first.has_value());
    CHECK(errorCode(*first) == codes::kCancelled);
    CHECK_FALSE(first->result.has_value());
    CHECK_FALSE(second.has_value());

    client.cancelPackage("org.example.other");
    REQUIRE(second.has_value());
    CHECK(errorCode(*second) == codes::kCancelled);
    CHECK(client.activeCount() == 0);
    client.cancel(id);  // already finished: ignored
}

TEST_CASE("misbehaving helpers produce errors, never results", "[extensions][host]") {
    const auto [mode, code] = GENERATE(table<const char*, QString>({
        {"crash", codes::kHelperFailed},
        {"garbage", codes::kMalformedResult},
        {"no-frame", codes::kProtocolError},
        {"two-frames", codes::kProtocolError},
        {"oversize-header", codes::kResponseTooLarge},
        {"unauthorized", codes::kUnauthorizedResult},
        {"exit-code", codes::kHelperFailed},
    }));
    INFO(mode);
    FakeMode fake(mode);
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));
    const RunOutcome outcome = waitFor(client, trivialRequest());
    CHECK_FALSE(outcome.result.has_value());
    CHECK(errorCode(outcome) == code);
}

TEST_CASE("helper stderr is drained and capped", "[extensions][host]") {
    FakeMode fake("stderr-flood");
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));
    const RunOutcome outcome = waitFor(client, trivialRequest());
    REQUIRE(outcome.ok());
    CHECK(outcome.diagnostics.toUtf8().size() == limits::kMaxDiagnosticsBytes);
}

TEST_CASE("requests are refused before spawning when they cannot run", "[extensions][host]") {
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH) + QStringLiteral(".missing"));
    CHECK(errorCode(waitFor(client, trivialRequest())) == codes::kHelperNotFound);

    FakeMode fake("hang");
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));
    client.setMaxConcurrent(1);
    RunRequest hang = trivialRequest();
    hang.timeoutMs = 20000;
    client.run(hang, [](const RunOutcome&) {});
    CHECK(errorCode(waitFor(client, trivialRequest())) == codes::kBusy);
    client.cancelAll();

    RunRequest huge = trivialRequest();
    huge.source = QString(limits::kMaxRequestFrameBytes / 6 + 10, QChar(0x01));  // \u0001 escapes
    CHECK(errorCode(waitFor(client, huge)) == codes::kRequestTooLarge);
}

TEST_CASE("destroying the client terminates its helpers", "[extensions][host]") {
    FakeMode fake("hang");
    std::optional<RunOutcome> outcome;
    {
        ExtensionHostClient client;
        client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));
        RunRequest request = trivialRequest();
        request.timeoutMs = 20000;
        client.run(request, [&](const RunOutcome& o) { outcome = o; });
        REQUIRE(client.activeCount() == 1);
    }
    QCoreApplication::processEvents();
    CHECK_FALSE(outcome.has_value());
}

#if defined(Q_OS_LINUX)
TEST_CASE("an allocating command dies at the memory cap without effects", "[extensions][host]") {
    qputenv("ZINC_EXTENSION_MEMORY_MB", "256");
    ExtensionHostClient client;
    useRealHelper(client);
    RunRequest request = sourceRequest(
        "(define (grow s n) (if (= n 0) s (grow (string-append s s) (- n 1))))"
        "(define-command \"c\" (lambda () (replace-selection (grow \"ab\" 40))))",
        "c", {kCapSelectionRead, kCapSelectionReplace});
    request.timeoutMs = 20000;
    const RunOutcome outcome = waitFor(client, request);
    qunsetenv("ZINC_EXTENSION_MEMORY_MB");
    CHECK_FALSE(outcome.result.has_value());
    // Either the helper crashes, or (std::bad_alloc caught in host_main) it answers with a
    // clean "out of memory" error; no result and no effect in both cases.
    const QString code = errorCode(outcome);
    CHECK((code == codes::kHelperFailed || code == codes::kSchemeError));
}
#endif
