// External REPL providers (plan/language-providers.md, milestone 2): headless conformance of
// SchemeReplSession in adapter mode against the Python reference adapter and a misbehaving fake.
// Needs python3 on PATH; skipped without it.

#include "extensions/ExtensionScan.hpp"
#include "extensions/ProviderProtocol.hpp"
#include "extensions/ReplProviders.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include "catch_qt.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <csignal>
#include <optional>

#if defined(Q_OS_UNIX)
#include <sys/types.h>
#endif

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

QString python() {
    return QStandardPaths::findExecutable(QStringLiteral("python3"));
}

#define REQUIRE_PYTHON() \
    do { if (python().isEmpty()) { SKIP("python3 is not on PATH"); } } while (false)

QString packageDir() {
    return fixturePath(QStringLiteral("packages/python-repl"));
}

AdapterLaunch referenceLaunch() {
    return AdapterLaunch{python(), {QStringLiteral("-u"), packageDir() + "/adapter.py"}, packageDir(),
                         QStringLiteral("python")};
}

AdapterLaunch fakeLaunch(const QStringList& extraArgs = {}) {
    const QString dir = fixturePath(QStringLiteral("adapters"));
    return AdapterLaunch{python(), QStringList{dir + "/fake_adapter.py"} + extraArgs, dir,
                         QStringLiteral("fake")};
}

struct FakeMode {
    explicit FakeMode(const char* mode) { qputenv("ZINC_FAKE_ADAPTER_MODE", mode); }
    ~FakeMode() { qunsetenv("ZINC_FAKE_ADAPTER_MODE"); }
};

ReplOutcome run(SchemeReplSession& session, const QString& code, int timeoutMs = 10000) {
    std::optional<ReplOutcome> outcome;
    QEventLoop loop;
    session.evaluateDetailed(code, timeoutMs, [&](const ReplOutcome& o) {
        outcome = o;
        loop.quit();
    });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!outcome) {
        loop.exec();
    }
    REQUIRE(outcome.has_value());
    return *outcome;
}

QString codeOf(const ReplOutcome& o) {
    return o.reply.error ? o.reply.error->code : QString();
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

std::unique_ptr<SchemeReplSession> sessionFor(const AdapterLaunch& launch) {
    auto session = std::make_unique<SchemeReplSession>();
    session->setAdapterLaunch(launch);
    session->setTerminateGraceMs(200);
    return session;
}

QString writeFile(const QDir& dir, const QString& name, const QByteArray& content) {
    QFile file(dir.filePath(name));
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(content);
    return file.fileName();
}

}  // namespace

// ---- Reference adapter ------------------------------------------------------------------

TEST_CASE("the reference adapter completes the handshake and evaluates", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    CHECK_FALSE(session->adapterHello().has_value());
    const ReplOutcome out = run(*session, "print('hi')\n40 + 2");
    REQUIRE(out.reply.ok());
    CHECK(out.reply.output == "hi\n");
    CHECK(out.reply.value == QString("42"));
    REQUIRE(session->adapterHello().has_value());
    CHECK(session->adapterHello()->provider == "python");
    CHECK(session->adapterHello()->operations.contains("eval"));
    CHECK(session->isExternal());
}

TEST_CASE("two submissions in one cell share a definition", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    const ReplOutcome first = run(*session, "x = 41");
    REQUIRE(first.reply.ok());
    CHECK_FALSE(first.reply.value.has_value());
    const ReplOutcome second = run(*session, "x + 1");
    REQUIRE(second.reply.ok());
    CHECK(second.reply.value == QString("42"));
    const ReplOutcome fn = run(*session, "def twice(n):\n    return n * 2\n");
    REQUIRE(fn.reply.ok());
    CHECK(run(*session, "twice(x)").reply.value == QString("82"));
}

TEST_CASE("cells are isolated from each other", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto a = sessionFor(referenceLaunch());
    auto b = sessionFor(referenceLaunch());
    REQUIRE(run(*a, "secret = 1").reply.ok());
    const ReplOutcome other = run(*b, "secret");
    REQUIRE_FALSE(other.reply.ok());
    CHECK(other.reply.error->message.contains("NameError"));
    CHECK(run(*a, "secret").reply.value == QString("1"));
}

TEST_CASE("evaluation errors carry a line and keep the session", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    const ReplOutcome err = run(*session, "a = 1\nb = a / 0");
    REQUIRE_FALSE(err.reply.ok());
    CHECK(err.reply.error->code == codes::kEvalError);
    CHECK(err.reply.error->line == 2);
    CHECK(err.reply.error->message.contains("ZeroDivisionError"));
    CHECK(err.lostPhase == ReplPhase::None);
    CHECK(session->isStarted());
    CHECK(run(*session, "a").reply.value == QString("1"));  // earlier statements survived
    const ReplOutcome syntax = run(*session, "(");
    REQUIRE_FALSE(syntax.reply.ok());
    CHECK(syntax.reply.error->message.contains("SyntaxError"));
    // input() cannot read the frame channel
    CHECK(run(*session, "input()").reply.error->message.contains("EOFError"));
    // A stray write to the real stdout does not corrupt a frame
    CHECK(run(*session, "import os\nos.write(1, b'garbage')\n7").reply.value == QString("7"));
}

TEST_CASE("Stop ends the session and its definitions are lost", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    QStringList ended;
    QObject::connect(session.get(), &SchemeReplSession::ended,
                     [&](const QString& code) { ended.append(code); });
    REQUIRE(run(*session, "x = 1").reply.ok());
    session->stop();
    CHECK(ended == QStringList{codes::kCancelled});
    CHECK_FALSE(session->isStarted());
    const ReplOutcome after = run(*session, "x");  // a fresh process
    REQUIRE_FALSE(after.reply.ok());
    CHECK(after.reply.error->message.contains("NameError"));
}

TEST_CASE("Stop while an evaluation runs cancels it", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    std::optional<ReplOutcome> outcome;
    session->evaluateDetailed("import time\ntime.sleep(30)", 60000, [&](const ReplOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return session->isStarted() && session->adapterHello().has_value(); }, 10000));
    session->stop();
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 5000));
    CHECK(codeOf(*outcome) == codes::kCancelled);
    CHECK(outcome->lostPhase == ReplPhase::Evaluation);
}

#if defined(Q_OS_UNIX)
TEST_CASE("Stop ends the adapter's whole process tree", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    const ReplOutcome spawn =
        run(*session, "import subprocess\nchild = subprocess.Popen(['sleep', '60'])\nprint(child.pid)");
    REQUIRE(spawn.reply.ok());
    const pid_t child = spawn.reply.output.trimmed().toInt();
    REQUIRE(child > 1);
    REQUIRE(::kill(child, 0) == 0);
    session->stop();
    // Reaped asynchronously: SIGTERM to the group, then SIGKILL. The child was ours, so once it
    // is dead it is a zombie of the adapter's tree or gone; kill(.., 0) fails only when gone, so
    // accept a state of Z (zombie) from /proc as dead too.
    const auto dead = [&] {
        if (::kill(child, 0) != 0) {
            return true;
        }
        QFile stat(QStringLiteral("/proc/%1/stat").arg(child));
        if (stat.open(QIODevice::ReadOnly)) {
            const QByteArray s = stat.readAll();
            return s.mid(s.lastIndexOf(')') + 2, 1) == "Z";
        }
        return true;
    };
    CHECK(waitUntil(dead, 8000));
}
#endif

TEST_CASE("the adapter starts in the package folder with its arguments, no shell", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    FakeMode mode("echo-cwd");
    // "$HOME; touch x" is one literal argument: nothing interprets it.
    auto session = sessionFor(fakeLaunch({QStringLiteral("--flag"), QStringLiteral("a b;$HOME")}));
    const ReplOutcome out = run(*session, "ignored");
    REQUIRE(out.reply.ok());
    CHECK(QDir(out.reply.output).canonicalPath() == QDir(fixturePath("adapters")).canonicalPath());
    CHECK(out.reply.value == QString(R"(["--flag", "a b;$HOME"])"));
}

TEST_CASE("nothing starts before the first evaluation", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    auto session = sessionFor(referenceLaunch());
    CHECK_FALSE(session->isStarted());
    session->stop();  // a no-op
    CHECK_FALSE(session->isStarted());
}

// ---- Misbehaving adapters ---------------------------------------------------------------

TEST_CASE("a protocol major mismatch is a clear error", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    FakeMode mode("wrong-protocol");
    auto session = sessionFor(fakeLaunch());
    const ReplOutcome out = run(*session, "x");
    CHECK(codeOf(out) == codes::kUnsupportedProtocol);
    CHECK(out.reply.error->message.contains("protocol 2"));
    CHECK(out.lostPhase == ReplPhase::Startup);
    CHECK_FALSE(session->isStarted());
}

TEST_CASE("bad handshakes end the session", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    SECTION("hello names another provider") {
        FakeMode mode("wrong-provider");
        auto session = sessionFor(fakeLaunch());
        CHECK(codeOf(run(*session, "x")) == codes::kProtocolError);
    }
    SECTION("hello is not JSON") {
        FakeMode mode("garbage-hello");
        auto session = sessionFor(fakeLaunch());
        CHECK(codeOf(run(*session, "x")) == codes::kProtocolError);
    }
    SECTION("stray text on stdout instead of a frame") {
        FakeMode mode("stray-stdout");
        auto session = sessionFor(fakeLaunch());
        const QString code = codeOf(run(*session, "x"));
        CHECK((code == codes::kResponseTooLarge || code == codes::kProtocolError));
    }
    SECTION("no hello in time") {
        FakeMode mode("no-hello");
        auto session = sessionFor(fakeLaunch());
        session->setStartupTimeoutMs(400);
        const ReplOutcome out = run(*session, "x");
        CHECK(codeOf(out) == codes::kTimeout);
        CHECK(out.lostPhase == ReplPhase::Startup);
    }
}

TEST_CASE("an adapter that dies is reported with its stderr", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    SECTION("before the hello") {
        FakeMode mode("exit-before-hello");
        auto session = sessionFor(fakeLaunch());
        const ReplOutcome out = run(*session, "x");
        CHECK(codeOf(out) == codes::kHelperFailed);
        CHECK(out.reply.error->message.contains("exited with code 4"));
        CHECK(out.reply.error->message.contains("fatal: cannot start"));
    }
    SECTION("during an evaluation") {
        FakeMode mode("crash");
        auto session = sessionFor(fakeLaunch());
        QStringList ended;
        QObject::connect(session.get(), &SchemeReplSession::ended,
                         [&](const QString& code, ReplPhase phase) {
                             ended.append(code + ":" + replPhaseName(phase));
                         });
        const ReplOutcome out = run(*session, "x");
        CHECK(codeOf(out) == codes::kHelperFailed);
        CHECK(out.reply.error->message.contains("boom: adapter crashed"));
        CHECK(out.lostPhase == ReplPhase::Evaluation);
        CHECK(ended == QStringList{"helper-failed:evaluation"});
    }
    SECTION("the program does not exist") {
        AdapterLaunch launch = fakeLaunch();
        launch.program = "/nonexistent/adapter";
        auto session = sessionFor(launch);
        CHECK(codeOf(run(*session, "x")) == codes::kHelperNotFound);
    }
}

TEST_CASE("malformed and mismatched results end the session", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    SECTION("malformed result") {
        FakeMode mode("malformed-result");
        auto session = sessionFor(fakeLaunch());
        CHECK(codeOf(run(*session, "x")) == codes::kMalformedResult);
        CHECK_FALSE(session->isStarted());
    }
    SECTION("result for another request") {
        FakeMode mode("wrong-id");
        auto session = sessionFor(fakeLaunch());
        CHECK(codeOf(run(*session, "x")) == codes::kProtocolError);
    }
    SECTION("a frame larger than the limit") {
        FakeMode mode("huge-frame");
        auto session = sessionFor(fakeLaunch());
        CHECK(codeOf(run(*session, "x")) == codes::kResponseTooLarge);
        CHECK_FALSE(session->isStarted());
    }
}

TEST_CASE("an evaluation that hangs times out without hanging the app", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    FakeMode mode("hang");
    auto session = sessionFor(fakeLaunch());
    session->setKillGraceMs(100);
    QElapsedTimer timer;
    timer.start();
    const ReplOutcome out = run(*session, "x", 300);
    CHECK(codeOf(out) == codes::kTimeout);
    CHECK(out.lostPhase == ReplPhase::Evaluation);
    CHECK(timer.elapsed() < 5000);
    CHECK_FALSE(session->isStarted());
}

TEST_CASE("oversized output is truncated, not fatal", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    FakeMode mode("big-output");
    auto session = sessionFor(fakeLaunch());
    const ReplOutcome out = run(*session, "x");
    REQUIRE(out.reply.ok());
    CHECK(out.reply.truncated);
    CHECK(out.reply.output.toUtf8().size() == limits::kMaxProviderOutputBytes);
    CHECK(out.reply.value->toUtf8().size() == limits::kMaxProviderValueBytes);
    CHECK(session->isStarted());
}

TEST_CASE("an adapter's code size limit is honoured without losing the session", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    FakeMode mode("limit");
    auto session = sessionFor(fakeLaunch());
    CHECK(run(*session, "short").reply.ok());
    const ReplOutcome big = run(*session, QString(50, 'a'));
    CHECK(codeOf(big) == codes::kRequestTooLarge);
    CHECK(session->isStarted());
    CHECK(run(*session, "short").reply.ok());
    // And Zinc's own limit applies before the adapter is even started.
    auto fresh = sessionFor(fakeLaunch());
    CHECK(codeOf(run(*fresh, QString(limits::kMaxProviderCodeBytes + 1, 'a'))) == codes::kRequestTooLarge);
    CHECK_FALSE(fresh->isStarted());
}

TEST_CASE("an adapter flooding stderr is capped", "[external-repl][provider-protocol]") {
    REQUIRE_PYTHON();
    FakeMode mode("stderr-flood");
    auto session = sessionFor(fakeLaunch());
    const ReplOutcome out = run(*session, "x");
    CHECK(codeOf(out) == codes::kHelperFailed);
    CHECK(session->diagnostics().toUtf8().size() <= limits::kMaxDiagnosticsBytes);
    CHECK(out.reply.error->message.size() < 4096 + 200);  // the message quotes only the tail
    CHECK(out.reply.error->message.contains("EEEE"));
}

// ---- Launch resolution (pure, no process) -----------------------------------------------

TEST_CASE("launch resolution stays inside the package", "[external-repl][provider-protocol]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QDir pkg(dir.path());
    REQUIRE(pkg.mkpath("bin"));
    writeFile(pkg, "adapter.py", "print()");
    const QString exe = writeFile(pkg, "bin/run", "#!/bin/sh\n");
    QFile(exe).setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    const FindOnPath fake = [](const QString& name) {
        return name == QLatin1String("python3") ? QStringLiteral("/usr/bin/python3") : QString();
    };

    SECTION("bare command on PATH plus package argument") {
        const auto r = resolveReplLaunch({"python3", {"-u", "adapter.py"}}, dir.path(), fake);
        REQUIRE(r.is_ok());
        CHECK(r.unwrap().program == "/usr/bin/python3");
        CHECK(r.unwrap().arguments
              == QStringList{"-u", QFileInfo(pkg.filePath("adapter.py")).canonicalFilePath()});
        CHECK(r.unwrap().workingDirectory == dir.path());
    }
    SECTION("package executable") {
#if defined(_WIN32)
        SKIP("a POSIX shell script with the owner exec bit is not an executable on Windows");
#endif
        const auto r = resolveReplLaunch({"./bin/run", {}}, dir.path(), fake);
        REQUIRE(r.is_ok());
        CHECK(r.unwrap().program == QFileInfo(exe).canonicalFilePath());
    }
    SECTION("missing interpreter") {
        const auto r = resolveReplLaunch({"ruby", {}}, dir.path(), fake);
        REQUIRE(r.is_err());
        CHECK(r.unwrap_err().code == "not-found");
        CHECK(r.unwrap_err().detail == "ruby");
    }
    SECTION("missing and non-executable files") {
        CHECK(resolveReplLaunch({"./bin/nope", {}}, dir.path(), fake).unwrap_err().code == "missing-file");
        CHECK(resolveReplLaunch({"python3", {"nope.py"}}, dir.path(), fake).unwrap_err().code == "missing-file");
        CHECK(resolveReplLaunch({"./adapter.py", {}}, dir.path(), fake).unwrap_err().code == "not-executable");
    }
#if defined(Q_OS_UNIX)
    SECTION("a symlink that leaves the package is refused") {
        QTemporaryDir outside;
        const QString target = writeFile(QDir(outside.path()), "evil.py", "x");
        REQUIRE(QFile::link(target, pkg.filePath("link.py")));
        CHECK(resolveReplLaunch({"python3", {"link.py"}}, dir.path(), fake).unwrap_err().code == "missing-file");
    }
#endif
}

TEST_CASE("an external provider's descriptor follows its manifest", "[external-repl][provider-protocol]") {
    const auto manifest = parseManifest(readFixture("packages/python-repl/manifest.json"));
    REQUIRE(manifest.is_ok());
    const auto providers = externalReplProviders(manifest.unwrap(), "/pkgs/py", "linux");
    REQUIRE(providers.size() == 1);
    const ReplProvider& p = providers.front();
    CHECK(p.id == "org.example.python-repl/python");
    CHECK(p.fence == "zinc-repl:org.example.python-repl/python");
    CHECK(p.label == "Python");
    CHECK(p.badge == "Python");
    CHECK(p.isExternal());
    CHECK(p.external()->launch->command == "python3");
    CHECK(p.external()->packageDir == "/pkgs/py");
    // no entry for another platform -> no launch
    CHECK_FALSE(externalReplProviders(manifest.unwrap(), "/pkgs/py", "plan9").front().external()->launch.has_value());
}

TEST_CASE("an external provider is unavailable until trusted", "[external-repl][repl-providers]") {
    const auto manifest = parseManifest(readFixture("packages/python-repl/manifest.json"));
    REQUIRE(manifest.is_ok());
    const ReplProvider p = externalReplProviders(manifest.unwrap(), packageDir(), "linux").front();
    ReplHostSettings host;
    const ProviderAvailability untrusted = providerAvailability(p, host);
    CHECK_FALSE(untrusted.available);
    CHECK(untrusted.code == (python().isEmpty() ? "not-found" : "untrusted"));
    CHECK_FALSE(isProviderAvailable(p, host));
    // Trusting is a host setting; whether python3 exists decides the rest.
    host.trustExternal = true;
    CHECK(providerAvailability(p, host).available == !python().isEmpty());
    if (python().isEmpty()) {
        CHECK(providerAvailability(p, host).code == "not-found");
    }
    const ReplProvider noPlatform = externalReplProviders(manifest.unwrap(), packageDir(), "plan9").front();
    CHECK(providerAvailability(noPlatform, host).code == "no-adapter");
    // The session spec carries the resolved launch.
    if (!python().isEmpty()) {
        const ReplSessionSpec spec = makeReplSessionSpec(p, host);
        CHECK(spec.external);
        CHECK(spec.helperProgram == python());
        CHECK(spec.arguments.first() == "-u");
        CHECK(spec.arguments.last().endsWith("adapter.py"));
        CHECK(spec.expectedProviderId == "python");
        CHECK(spec.workingDirectory == packageDir());
    }
}

TEST_CASE("the reference package is a valid provider-only package", "[external-repl][manifest]") {
    const auto scanned = scanExtensionsDirectory(fixturePath("packages"));
    const auto it = std::find_if(scanned.cbegin(), scanned.cend(),
                                 [](const ScannedExtension& s) { return s.folderName == "python-repl"; });
    REQUIRE(it != scanned.cend());
    CHECK(it->issues.isEmpty());
    CHECK(it->valid());
    CHECK(it->manifest->entry.isEmpty());
}

TEST_CASE("duplicate package IDs list both packages and register neither provider", "[external-repl][manifest]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QByteArray manifest = readFixture("packages/python-repl/manifest.json");
    for (const char* folder : {"a-first", "b-second"}) {
        QDir(dir.path()).mkpath(folder);
        writeFile(QDir(dir.path()).filePath(folder), "manifest.json", manifest);
    }
    const auto scanned = scanExtensionsDirectory(dir.path());
    REQUIRE(scanned.size() == 2);
    for (const auto& s : scanned) {
        CHECK_FALSE(s.valid());
        REQUIRE(s.issues.size() == 1);
        CHECK(s.issues.front().code == "duplicate-id");
    }
    // A command-only duplicate keeps the old behaviour: the first stays valid.
    QTemporaryDir other;
    for (const char* folder : {"a-first", "b-second"}) {
        QDir(other.path()).mkpath(folder);
        writeFile(QDir(other.path()).filePath(folder), "manifest.json", readFixture("packages/word-count/manifest.json"));
        writeFile(QDir(other.path()).filePath(folder), "main.scm", readFixture("packages/word-count/main.scm"));
    }
    const auto commands = scanExtensionsDirectory(other.path());
    REQUIRE(commands.size() == 2);
    CHECK(commands[0].valid());
    CHECK_FALSE(commands[1].valid());
}
