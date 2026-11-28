// Helper lifecycle on the app side: process groups, the startup / init / evaluation watchdogs,
// cancellation in every phase, and init path resolution. Uses the fake helper (modes in
// fake_host_main.cpp), so none of it needs the Gambit helper.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/GambitInit.hpp"
#include "extensions/ProcessGroup.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <optional>

#if !defined(Q_OS_WIN)
#include <csignal>
#include <sys/types.h>
#endif

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

template <typename Pred>
bool waitUntil(Pred done, int maxMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < maxMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

void waitMs(int ms) {
    waitUntil([] { return false; }, ms);
}

struct EnvVar {
    EnvVar(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
    ~EnvVar() { qunsetenv(name_); }
    const char* name_;
};

const QString kFake = QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH);

struct Result {
    std::optional<ReplOutcome> outcome;
    int calls = 0;
};

void startEval(SchemeReplSession& session, Result& result, int timeoutMs = 5000) {
    session.evaluateDetailed("1", timeoutMs, [&result](const ReplOutcome& o) {
        result.outcome = o;
        ++result.calls;
    });
}

QString codeOf(const ReplOutcome& o) {
    return o.reply.error ? o.reply.error->code : QString();
}

#if !defined(Q_OS_WIN)
bool pidAlive(qint64 pid) {
    return ::kill(static_cast<pid_t>(pid), 0) == 0;
}

// The pid the fake helper's background child wrote, once it has.
qint64 readPid(const QString& path) {
    qint64 pid = 0;
    waitUntil(
        [&] {
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                pid = file.readAll().trimmed().toLongLong();
            }
            return pid > 0;
        },
        5000);
    return pid;
}
#endif

RunRequest simpleRequest(int timeoutMs) {
    RunRequest request = sourceRequest("(define-command \"c\" (lambda () (message \"ok\")))", "c", {});
    request.timeoutMs = timeoutMs;
    return request;
}

}  // namespace

TEST_CASE("the init path comes from ZINC_GAMBIT_INIT, else the app config folder",
          "[extensions][init]") {
    CHECK(resolveGambitInitPath({}, {}, "/home/u/.config/Zinc/Zinc") ==
          QStringLiteral("/home/u/.config/Zinc/Zinc/init.scm"));
    CHECK(resolveGambitInitPath("/x/other.scm", {}, "/home/u/.config/Zinc/Zinc") ==
          QStringLiteral("/x/other.scm"));
    CHECK(resolveGambitInitPath({}, "1", "/home/u/.config/Zinc/Zinc").isEmpty());
    CHECK(resolveGambitInitPath("/x/other.scm", "1", "/home/u/.config/Zinc/Zinc").isEmpty());
    // Only "1" disables init.
    CHECK(resolveGambitInitPath({}, "0", "/c") == QStringLiteral("/c/init.scm"));
    CHECK(resolveGambitInitPath({}, {}, {}).isEmpty());
}

TEST_CASE("gambitInitPath reads the environment and the Zinc config folder", "[extensions][init]") {
    {
        EnvVar init("ZINC_GAMBIT_INIT", "/tmp/zinc-init-test.scm");
        CHECK(gambitInitPath() == QStringLiteral("/tmp/zinc-init-test.scm"));
        EnvVar off("ZINC_GAMBIT_NO_INIT", "1");
        CHECK(gambitInitPath().isEmpty());
    }
    const QString previousOrg = QCoreApplication::organizationName();
    const QString previousApp = QCoreApplication::applicationName();
    QCoreApplication::setOrganizationName("Zinc");
    QCoreApplication::setApplicationName("Zinc");
    const QString path = gambitInitPath();
    QCoreApplication::setOrganizationName(previousOrg);
    QCoreApplication::setApplicationName(previousApp);
#if defined(Q_OS_LINUX)
    CHECK(path.endsWith(QStringLiteral("/Zinc/Zinc/init.scm")));  // ~/.config/Zinc/Zinc/init.scm
#endif
    CHECK(path.endsWith(QStringLiteral("init.scm")));
}

TEST_CASE("a helper that never says ready ends the session in the startup phase",
          "[extensions][session][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "no-ready");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setStartupTimeoutMs(300);
    session.setTerminateGraceMs(100);
    Result result;
    startEval(session, result);
    REQUIRE(waitUntil([&] { return result.calls > 0; }, 5000));
    CHECK(codeOf(*result.outcome) == codes::kTimeout);
    CHECK(result.outcome->lostPhase == ReplPhase::Startup);
    CHECK_FALSE(session.isStarted());
    waitMs(100);
    CHECK(result.calls == 1);
}

TEST_CASE("an init that never replies ends the session in the init phase",
          "[extensions][session][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "hang");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setInitPath("/nonexistent/init.scm");
    session.setInitTimeoutMs(300);
    session.setTerminateGraceMs(100);
    Result result;
    startEval(session, result);
    REQUIRE(waitUntil([&] { return result.calls > 0; }, 5000));
    CHECK(codeOf(*result.outcome) == codes::kTimeout);
    CHECK(result.outcome->lostPhase == ReplPhase::Init);
    CHECK_FALSE(result.outcome->init.has_value());
}

TEST_CASE("stop during startup, init and evaluation each finish once with their phase",
          "[extensions][session][stop]") {
    struct Case { const char* mode; bool withInit; ReplPhase phase; };
    const Case cases[] = {
        {"no-ready", false, ReplPhase::Startup},
        {"hang", true, ReplPhase::Init},
        {"hang", false, ReplPhase::Evaluation},
    };
    for (const Case& c : cases) {
        INFO(c.mode << " init=" << c.withInit);
        EnvVar mode("ZINC_FAKE_HOST_MODE", c.mode);
        SchemeReplSession session;
        session.setHelperProgram(kFake);
        session.setTerminateGraceMs(100);
        if (c.withInit) session.setInitPath("/nonexistent/init.scm");
        int ended = 0;
        ReplPhase endedPhase = ReplPhase::None;
        QObject::connect(&session, &SchemeReplSession::ended, &session,
                         [&](const QString&, ReplPhase p) { ++ended; endedPhase = p; });
        Result result;
        startEval(session, result, 30000);
        waitMs(300);
        session.stop();
        REQUIRE(waitUntil([&] { return result.calls > 0; }, 2000));
        CHECK(codeOf(*result.outcome) == codes::kCancelled);
        CHECK(result.outcome->lostPhase == c.phase);
        CHECK(ended == 1);
        CHECK(endedPhase == c.phase);
        waitMs(100);
        CHECK(result.calls == 1);
    }
}

TEST_CASE("a reply that arrives after stop is discarded", "[extensions][session][stop]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "late-reply");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(50);
    Result result;
    startEval(session, result, 30000);
    waitMs(200);
    session.stop();
    waitMs(1000);  // past the moment the helper would have replied
    CHECK(result.calls == 1);
    CHECK(codeOf(*result.outcome) == codes::kCancelled);
}

TEST_CASE("an unlimited evaluation has no parent deadline", "[extensions][session][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "late-reply");  // answers after 600 ms
    {
        SchemeReplSession session;
        session.setHelperProgram(kFake);
        session.setKillGraceMs(50);
        Result result;
        startEval(session, result, limits::kUnlimitedTimeoutMs);
        REQUIRE(waitUntil([&] { return result.calls > 0; }, 5000));
        CHECK(result.outcome->reply.ok());
        CHECK(result.outcome->lostPhase == ReplPhase::None);
    }
    {
        SchemeReplSession session;
        session.setHelperProgram(kFake);
        session.setKillGraceMs(50);
        session.setTerminateGraceMs(50);
        Result result;
        startEval(session, result, 100);
        REQUIRE(waitUntil([&] { return result.calls > 0; }, 5000));
        CHECK(codeOf(*result.outcome) == codes::kTimeout);
        CHECK(result.outcome->lostPhase == ReplPhase::Evaluation);
    }
}

TEST_CASE("a one-shot run times out in the startup phase", "[extensions][host][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "no-ready");
    ExtensionHostClient client;
    client.setHelperProgram(kFake);
    client.setStartupTimeoutMs(300);
    client.setTerminateGraceMs(100);
    std::optional<RunOutcome> outcome;
    client.run(simpleRequest(5000), [&](const RunOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 5000));
    REQUIRE(outcome->error);
    CHECK(outcome->error->code == codes::kTimeout);
    CHECK(outcome->error->message.contains(QStringLiteral("startup")));
}

TEST_CASE("a one-shot init that never finishes times out in the init phase",
          "[extensions][host][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "init-hang");
    ExtensionHostClient client;
    client.setHelperProgram(kFake);
    client.setInitTimeoutMs(300);
    client.setTerminateGraceMs(100);
    RunRequest request = simpleRequest(60000);  // the command deadline must not apply yet
    request.initPath = "/nonexistent/init.scm";
    std::optional<RunOutcome> outcome;
    client.run(request, [&](const RunOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 5000));
    REQUIRE(outcome->error);
    CHECK(outcome->error->code == codes::kTimeout);
    CHECK(outcome->error->message.contains(QStringLiteral("init")));
}

TEST_CASE("a successful init longer than the command's deadline does not time it out",
          "[extensions][host][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "slow-init");  // init takes 1.5 s
    ExtensionHostClient client;
    client.setHelperProgram(kFake);
    client.setKillGraceMs(100);
    RunRequest request = simpleRequest(500);
    request.initPath = "/nonexistent/init.scm";
    std::optional<RunOutcome> outcome;
    client.run(request, [&](const RunOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 10000));
    REQUIRE(outcome->ok());
    CHECK(outcome->result->text == QStringLiteral("after init"));
}

TEST_CASE("cancelling a one-shot run in its startup phase completes it once",
          "[extensions][host][stop]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "no-ready");
    ExtensionHostClient client;
    client.setHelperProgram(kFake);
    client.setTerminateGraceMs(100);
    int calls = 0;
    QString code;
    const quint64 id = client.run(simpleRequest(5000), [&](const RunOutcome& o) {
        ++calls;
        code = o.error ? o.error->code : QString();
    });
    waitMs(200);
    client.cancel(id);
    waitMs(300);
    CHECK(calls == 1);
    CHECK(code == codes::kCancelled);
}

#if !defined(Q_OS_WIN)

TEST_CASE("stopping a REPL session kills the process group, children included",
          "[extensions][session][group]") {
    QTemporaryDir dir;
    const QString pidFile = dir.filePath("child.pid");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "spawn-child");
    EnvVar pidVar("ZINC_FAKE_PIDFILE", pidFile.toUtf8());
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(200);
    Result result;
    startEval(session, result, 30000);
    const qint64 child = readPid(pidFile);
    REQUIRE(child > 0);
    REQUIRE(pidAlive(child));
    session.stop();
    CHECK(waitUntil([&] { return !pidAlive(child); }, 3000));
}

TEST_CASE("destroying a REPL session kills its children", "[extensions][session][group]") {
    QTemporaryDir dir;
    const QString pidFile = dir.filePath("child.pid");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "spawn-child");
    EnvVar pidVar("ZINC_FAKE_PIDFILE", pidFile.toUtf8());
    qint64 child = 0;
    {
        SchemeReplSession session;
        session.setHelperProgram(kFake);
        Result result;
        startEval(session, result, 30000);
        child = readPid(pidFile);
        REQUIRE(child > 0);
    }
    CHECK(waitUntil([&] { return !pidAlive(child); }, 3000));
}

TEST_CASE("a helper crash with a live child still kills the child", "[extensions][session][group]") {
    QTemporaryDir dir;
    const QString pidFile = dir.filePath("child.pid");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "spawn-child");
    EnvVar after("ZINC_FAKE_AFTER", "crash");
    EnvVar pidVar("ZINC_FAKE_PIDFILE", pidFile.toUtf8());
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(200);
    Result result;
    startEval(session, result, 30000);
    REQUIRE(waitUntil([&] { return result.calls > 0; }, 5000));
    CHECK(codeOf(*result.outcome) == codes::kHelperFailed);
    CHECK(result.outcome->lostPhase == ReplPhase::Evaluation);
    const qint64 child = readPid(pidFile);
    REQUIRE(child > 0);
    CHECK(waitUntil([&] { return !pidAlive(child); }, 3000));
}

TEST_CASE("cancelling a one-shot run kills the group, children included",
          "[extensions][host][group]") {
    QTemporaryDir dir;
    const QString pidFile = dir.filePath("child.pid");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "spawn-child");
    EnvVar pidVar("ZINC_FAKE_PIDFILE", pidFile.toUtf8());
    ExtensionHostClient client;
    client.setHelperProgram(kFake);
    client.setTerminateGraceMs(200);
    const quint64 id = client.run(simpleRequest(30000), [](const RunOutcome&) {});
    const qint64 child = readPid(pidFile);
    REQUIRE(child > 0);
    client.cancel(id);
    CHECK(waitUntil([&] { return !pidAlive(child); }, 3000));
}

TEST_CASE("a one-shot helper's group is gone after the run, even after a crash",
          "[extensions][host][group]") {
    QTemporaryDir dir;
    const QString pidFile = dir.filePath("child.pid");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "spawn-child");
    EnvVar after("ZINC_FAKE_AFTER", "crash");
    EnvVar pidVar("ZINC_FAKE_PIDFILE", pidFile.toUtf8());
    ExtensionHostClient client;
    client.setHelperProgram(kFake);
    client.setTerminateGraceMs(200);
    std::optional<RunOutcome> outcome;
    client.run(simpleRequest(30000), [&](const RunOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 5000));
    CHECK(outcome->error->code == codes::kHelperFailed);
    const qint64 child = readPid(pidFile);
    REQUIRE(child > 0);
    CHECK(waitUntil([&] { return !pidAlive(child); }, 3000));
}

#endif
