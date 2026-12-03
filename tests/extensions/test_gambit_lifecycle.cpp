// Gambit helper lifecycle through the app-side classes: init files, unlimited evaluation,
// cancellation during init and the process group (children of user code die with the session).

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <optional>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <sys/types.h>
#endif

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

// A shell command that takes about `seconds` (cmd.exe has no sleep; ping waits 1 s between echoes).
QString sleepCommand(int seconds) {
#if defined(Q_OS_WIN)
    return QStringLiteral("ping -n %1 127.0.0.1 >NUL").arg(seconds + 1);
#else
    return QStringLiteral("sleep %1").arg(seconds);
#endif
}

template <typename Pred>
bool waitUntil(Pred done, int maxMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < maxMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

QString writeFile(const QTemporaryDir& dir, const QString& name, const QString& text) {
    const QString path = dir.filePath(name);
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(text.toUtf8());
    return path;
}

ReplOutcome evalDetailed(SchemeReplSession& session, const QString& source, int timeoutMs = 10000) {
    std::optional<ReplOutcome> outcome;
    session.evaluateDetailed(source, timeoutMs, [&](const ReplOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 60000));
    return *outcome;
}

void useGambit(SchemeReplSession& session) {
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    session.setTerminateGraceMs(500);
}

}  // namespace

TEST_CASE("a Gambit session loads its init file before the first evaluation",
          "[extensions][gambit][init]") {
    QTemporaryDir dir;
    SchemeReplSession session;
    useGambit(session);
    session.setInitPath(writeFile(dir, "init.scm", "(define from-init 42)\n(display \"hi\")\n"));
    const ReplOutcome first = evalDetailed(session, "from-init");
    REQUIRE(first.reply.ok());
    CHECK(first.reply.value == QStringLiteral("42"));
    REQUIRE(first.init.has_value());
    CHECK(first.init->ok());
    CHECK(first.init->output == QStringLiteral("hi"));
    // Init runs once per helper start.
    const ReplOutcome second = evalDetailed(session, "from-init");
    CHECK(second.reply.value == QStringLiteral("42"));
    CHECK_FALSE(second.init.has_value());
}

TEST_CASE("a missing init file is fine", "[extensions][gambit][init]") {
    SchemeReplSession session;
    useGambit(session);
    session.setInitPath(QStringLiteral("/nonexistent/zinc/init.scm"));
    const ReplOutcome outcome = evalDetailed(session, "(+ 1 2)");
    CHECK(outcome.reply.value == QStringLiteral("3"));
    REQUIRE(outcome.init.has_value());
    CHECK(outcome.init->ok());
}

TEST_CASE("an init error is reported with its line and the cell still runs",
          "[extensions][gambit][init]") {
    QTemporaryDir dir;
    SchemeReplSession session;
    useGambit(session);
    session.setInitPath(writeFile(dir, "init.scm", "(define a 1)\n(car 5)\n(define b 2)\n"));
    const ReplOutcome outcome = evalDetailed(session, "(list a)");
    REQUIRE(outcome.init.has_value());
    REQUIRE_FALSE(outcome.init->ok());
    CHECK(outcome.init->error->code == codes::kInitError);
    CHECK(outcome.init->error->line == 2);
    REQUIRE(outcome.reply.ok());
    CHECK(outcome.reply.value == QStringLiteral("(1)"));
}

TEST_CASE("stop during a long init ends the session in the init phase",
          "[extensions][gambit][init][stop]") {
    QTemporaryDir dir;
    SchemeReplSession session;
    useGambit(session);
    session.setInitPath(writeFile(dir, "init.scm", "(let loop () (loop))\n"));
    std::optional<ReplOutcome> outcome;
    session.evaluateDetailed("1", 10000, [&](const ReplOutcome& o) { outcome = o; });
    waitUntil([] { return false; }, 700);
    REQUIRE_FALSE(outcome.has_value());
    session.stop();
    REQUIRE(outcome.has_value());
    CHECK(outcome->reply.error->code == codes::kCancelled);
    CHECK(outcome->lostPhase == ReplPhase::Init);
    // The next run starts a fresh helper (same init: stop again).
    session.setInitPath({});
    CHECK(evalDetailed(session, "(+ 1 1)").reply.value == QStringLiteral("2"));
}

TEST_CASE("an unlimited Gambit evaluation outlasts any parent deadline",
          "[extensions][gambit][timeout]") {
    SchemeReplSession session;
    useGambit(session);
    session.setKillGraceMs(100);
    QElapsedTimer timer;
    timer.start();
    const ReplOutcome outcome =
        evalDetailed(session, QStringLiteral("(shell-command \"%1\") 'done").arg(sleepCommand(2)), limits::kUnlimitedTimeoutMs);
    REQUIRE(outcome.reply.ok());
    CHECK(outcome.reply.value == QStringLiteral("done"));
    CHECK(timer.elapsed() >= 2000);
}

TEST_CASE("a one-shot Gambit init longer than the command deadline still runs the command",
          "[extensions][gambit][init][timeout]") {
    QTemporaryDir dir;
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    client.setKillGraceMs(100);
    RunRequest request = sourceRequest("(define-command \"c\" (lambda () (message \"ok\")))", "c", {});
    request.timeoutMs = 700;
    request.initPath = writeFile(dir, "init.scm", QStringLiteral("(shell-command \"%1\")\n").arg(sleepCommand(2)));
    std::optional<RunOutcome> outcome;
    client.run(request, [&](const RunOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 30000));
    REQUIRE(outcome->ok());
    CHECK(outcome->result->text == QStringLiteral("ok"));
}

#if !defined(Q_OS_WIN)
TEST_CASE("stopping a Gambit session kills a background process its code started",
          "[extensions][gambit][group]") {
    QTemporaryDir dir;
    const QString pidFile = dir.filePath("child.pid");
    SchemeReplSession session;
    useGambit(session);
    const ReplOutcome started =
        evalDetailed(session, QStringLiteral("(shell-command \"sleep 30 & echo $! > '%1'\")").arg(pidFile));
    REQUIRE(started.reply.ok());
    QFile file(pidFile);
    REQUIRE(file.open(QIODevice::ReadOnly));
    const qint64 child = file.readAll().trimmed().toLongLong();
    REQUIRE(child > 0);
    REQUIRE(::kill(static_cast<pid_t>(child), 0) == 0);
    session.stop();
    CHECK(waitUntil([&] { return ::kill(static_cast<pid_t>(child), 0) != 0; }, 3000));
}
#endif

#if defined(Q_OS_WIN)
namespace {
bool processAlive(qint64 pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) {
        return false;
    }
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}
}  // namespace

// Windows counterpart: the helper runs in a kill-on-close Job Object (ProcessGroup), so a child
// that user code started dies with the session.
TEST_CASE("stopping a Gambit session kills a background process its code started (Job Object)",
          "[extensions][gambit][group]") {
    SchemeReplSession session;
    useGambit(session);
    const ReplOutcome started = evalDetailed(
        session,
        QStringLiteral("(process-pid (open-process (list path: \"ping.exe\" arguments: (list \"-n\" \"60\" \"127.0.0.1\")"
                       " stdin-redirection: #f stdout-redirection: #f stderr-redirection: #f)))"));
    REQUIRE(started.reply.ok());
    const qint64 child = started.reply.value.value_or(QString()).toLongLong();
    REQUIRE(child > 0);
    REQUIRE(processAlive(child));
    session.stop();
    CHECK(waitUntil([&] { return !processAlive(child); }, 5000));
}
#endif
