#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <csignal>
#include <vector>

#include "application/Endpoint.hpp"
#include "daemon/DaemonApplication.hpp"
#include "daemon/DaemonConfig.hpp"
#include "daemon/SignalWatcher.hpp"
#include "ui/DataStore.hpp"
#include "ui/WorkspaceDirectory.hpp"
#include "ui/application/ApiServer.hpp"
#include "ui/application/ApplicationApiServiceHost.hpp"
#include "ui/application/DataStoreServices.hpp"

namespace {

namespace ep = zinc::application::endpoint;
using namespace zinc::daemon;
using namespace zinc::ui;

class ScopedEnv {
public:
    void set(const char* name, const QString& value) {
        save(name);
        qputenv(name, value.toUtf8());
    }

    void unset(const char* name) {
        save(name);
        qunsetenv(name);
    }

    ~ScopedEnv() {
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
            if (it->had) {
                qputenv(it->name, it->value.toUtf8());
            } else {
                qunsetenv(it->name);
            }
        }
    }

private:
    void save(const char* name) {
        saved_.push_back({name, qEnvironmentVariableIsSet(name), qEnvironmentVariable(name)});
    }

    struct Entry {
        const char* name;
        bool had;
        QString value;
    };
    std::vector<Entry> saved_;
};

QProcessEnvironment cleanDaemonEnv(const QTemporaryDir& root) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("DISPLAY"));
    env.remove(QStringLiteral("WAYLAND_DISPLAY"));
    env.remove(QStringLiteral("QT_QPA_PLATFORM"));
    env.remove(QStringLiteral("ZINC_DB_PATH"));
    env.remove(QStringLiteral("ZINC_ATTACHMENTS_DIR"));
    env.remove(QStringLiteral("ZINC_WORKSPACE_PATH"));
    env.remove(QStringLiteral("ZINC_API_DISABLE"));
    env.insert(QStringLiteral("HOME"), root.filePath(QStringLiteral("home")));
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), root.filePath(QStringLiteral("xdg-config")));
    env.insert(QStringLiteral("ZINC_API_RUNTIME_DIR"), root.filePath(QStringLiteral("runtime")));
    env.insert(QStringLiteral("ZINC_SYNC_PORT"), QStringLiteral("0"));
    env.insert(QStringLiteral("ZINC_SYNC_DISABLE_DISCOVERY"), QStringLiteral("1"));
    return env;
}

void initWorkspaceWithDb(const QString& wsPath) {
    REQUIRE(QDir().mkpath(wsPath));
    {
        QString wsErr;
        auto ws = WorkspaceDirectory::open(wsPath, wsErr, false, WorkspaceDirectory::OpenMode::CreateOrOpen);
        REQUIRE(ws != nullptr);
    }
    DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(wsPath)));
    REQUIRE(store.isReady());
    REQUIRE(store.closeDatabase());
}

} // namespace

TEST_CASE("Endpoint: scopeKey workspace identity, symlink invariance, and selector conflicts", "[daemon][ownership]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    const QString ws1 = dir.filePath(QStringLiteral("ws1"));
    const QString ws2 = dir.filePath(QStringLiteral("ws2"));
    REQUIRE(QDir().mkpath(ws1));
    REQUIRE(QDir().mkpath(ws2));

#ifdef Q_OS_UNIX
    const QString ws1Link = dir.filePath(QStringLiteral("ws1-link"));
    REQUIRE(QFile::link(ws1, ws1Link));
#endif

    ep::ScopeInputs in1;
    in1.user = QStringLiteral("alice");
    in1.configLocation = QStringLiteral("/tmp/cfg-a");
    in1.appName = QStringLiteral("Zinc");
    in1.workspacePath = ws1;

    ep::ScopeInputs in1DiffProfile = in1;
    in1DiffProfile.configLocation = QStringLiteral("/tmp/cfg-b");
    in1DiffProfile.appName = QStringLiteral("zincd");

    CHECK(ep::scopeKey(in1) == ep::scopeKey(in1DiffProfile));

#ifdef Q_OS_UNIX
    ep::ScopeInputs in1Symlink = in1;
    in1Symlink.workspacePath = ws1Link;
    CHECK(ep::scopeKey(in1) == ep::scopeKey(in1Symlink));
#endif

    ep::ScopeInputs in2 = in1;
    in2.workspacePath = ws2;
    CHECK(ep::scopeKey(in1) != ep::scopeKey(in2));

    QString err;
    CHECK_FALSE(ep::hasConflictingSelectors(in1, &err));

    ep::ScopeInputs withDb = in1;
    withDb.dbPath = dir.filePath(QStringLiteral("legacy.db"));
    CHECK(ep::hasConflictingSelectors(withDb, &err));
    CHECK_FALSE(err.isEmpty());

    err.clear();
    ep::ScopeInputs withAtt = in1;
    withAtt.attachmentsDir = dir.filePath(QStringLiteral("att"));
    CHECK(ep::hasConflictingSelectors(withAtt, &err));
    CHECK_FALSE(err.isEmpty());

    const QString key = ep::scopeKey(in1);
    const QString rt = dir.filePath(QStringLiteral("runtime/zinc-api"));
    const auto ctrl = ep::controlPathsFor(rt, key);
#ifdef Q_OS_UNIX
    CHECK(ctrl.socket == QDir(rt).filePath(QStringLiteral("c-") + key + QStringLiteral(".s")));
#endif
    CHECK(ctrl.claimLock == QDir(rt).filePath(QStringLiteral("a-") + key + QStringLiteral(".lock")));
}

TEST_CASE("WorkspaceDirectory: openExisting checks, non-creation, and cross-profile lock", "[daemon][ownership]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    const QString missingDir = dir.filePath(QStringLiteral("does-not-exist"));
    QString err;
    CHECK(WorkspaceDirectory::openExisting(missingDir, err) == nullptr);
    CHECK_FALSE(QFileInfo::exists(missingDir));

    const QString uninitDir = dir.filePath(QStringLiteral("uninit"));
    REQUIRE(QDir().mkpath(uninitDir));
    CHECK(WorkspaceDirectory::openExisting(uninitDir, err) == nullptr);
    CHECK(QDir(uninitDir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty());

    const QString noDbDir = dir.filePath(QStringLiteral("no-db"));
    REQUIRE(QDir().mkpath(noDbDir));
    {
        auto wsOnly = WorkspaceDirectory::open(noDbDir, err, false, WorkspaceDirectory::OpenMode::CreateOrOpen);
        REQUIRE(wsOnly != nullptr);
    }
    REQUIRE_FALSE(QFileInfo::exists(QDir(noDbDir).filePath(QStringLiteral(".zinc/zinc.db"))));
    CHECK(WorkspaceDirectory::openExisting(noDbDir, err) == nullptr);
    CHECK_FALSE(QFileInfo::exists(QDir(noDbDir).filePath(QStringLiteral(".zinc/zinc.db"))));
    CHECK_FALSE(QFileInfo::exists(QDir(noDbDir).filePath(QStringLiteral(".zinc-workspace.lock"))));

    const QString validDir = dir.filePath(QStringLiteral("valid-ws"));
    initWorkspaceWithDb(validDir);

    auto first = WorkspaceDirectory::openExisting(validDir, err);
    REQUIRE(first != nullptr);

    // A different HOME / ZINC_API_RUNTIME_DIR still sees `.zinc-workspace.lock`.
    ScopedEnv env;
    env.set("HOME", dir.filePath(QStringLiteral("other-home")));
    env.set("ZINC_API_RUNTIME_DIR", dir.filePath(QStringLiteral("other-runtime")));
    QString secondErr;
    CHECK(WorkspaceDirectory::openExisting(validDir, secondErr) == nullptr);
    CHECK(WorkspaceDirectory::open(validDir, secondErr, false, WorkspaceDirectory::OpenMode::CreateOrOpen) == nullptr);
}

TEST_CASE("ApplicationApiServiceHost and DaemonApplication: ownership claim, stale takeover, and duplicate owner refusal", "[daemon][ownership]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    const QString wsPath = dir.filePath(QStringLiteral("ws"));
    initWorkspaceWithDb(wsPath);

    const QString rtBase = dir.filePath(QStringLiteral("runtime-base"));
    const QString rtDir = resolveRuntimeDirectory(rtBase);

    SECTION("ApplicationApiServiceHost single owner and ZINC_API_DISABLE=1 handling") {
        ApplicationApiServiceHost host1;
        ApplicationApiServiceHost::StartOptions opts;
        opts.scopeKey = QStringLiteral("0123456789abcdef");
        opts.runtimeDirectory = rtDir;
        opts.claimTimeoutMs = 0;

        ApiServerHooks hooks;
        hooks.context = []() { return unavailableContext(QStringLiteral("test"), QStringLiteral("test")); };

        QString err;
        REQUIRE(host1.start(opts, hooks, &err));
        CHECK(host1.serving());

        ApplicationApiServiceHost host2;
        CHECK_FALSE(host2.start(opts, hooks, &err));
        CHECK_FALSE(host2.serving());

        host1.shutdown();
        CHECK_FALSE(host1.serving());

        ScopedEnv env;
        env.set("ZINC_API_DISABLE", QStringLiteral("1"));
        ApplicationApiServiceHost hostDisabled;
        opts.respectDisableEnv = true;
        CHECK_FALSE(hostDisabled.start(opts, hooks, &err));
        CHECK_FALSE(hostDisabled.serving());
    }

    SECTION("Stale ownership claim takeover after abrupt process termination") {
        const QString stateDir = dir.filePath(QStringLiteral("state"));
        QProcess proc;
        proc.setProcessEnvironment(cleanDaemonEnv(dir));
        auto guard = qScopeGuard([&]() {
            if (proc.state() != QProcess::NotRunning) {
                proc.kill();
                proc.waitForFinished(5000);
            }
        });

        proc.start(QStringLiteral(ZINCD_BINARY_PATH), {
            QStringLiteral("--workspace"), wsPath,
            QStringLiteral("--state-dir"), stateDir,
            QStringLiteral("--runtime-dir"), rtBase,
        });
        REQUIRE(proc.waitForStarted(10000));

        const auto cur = ep::currentScopeInputs();
        ep::ScopeInputs scopeIn;
        scopeIn.user = cur.user;
        scopeIn.workspacePath = ep::canonicalWorkspacePath(wsPath);
        const QString key = ep::scopeKey(scopeIn);
        const auto paths = ep::pathsFor(rtDir, key);

        // Wait until the daemon has acquired the lock and opened its API socket.
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 5000 && !QFileInfo::exists(paths.socket)) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        }
        REQUIRE(QFileInfo::exists(paths.socket));
        REQUIRE(QFileInfo::exists(paths.claimLock));

        // Abruptly kill the daemon so it leaves behind stale socket and lock files.
        proc.kill();
        REQUIRE(proc.waitForFinished(5000));
        REQUIRE(QFileInfo::exists(paths.claimLock));

        ApplicationApiServiceHost host;
        ApplicationApiServiceHost::StartOptions opts;
        opts.scopeKey = key;
        opts.runtimeDirectory = rtDir;
        opts.claimTimeoutMs = 0;

        ApiServerHooks hooks;
        hooks.context = []() { return unavailableContext(QStringLiteral("test"), QStringLiteral("test")); };

        QString err;
        REQUIRE(host.start(opts, hooks, &err));
        CHECK(host.serving());
        host.shutdown();
    }

    SECTION("DaemonApplication rejects duplicate owner on same workspace") {
        const auto parsed = parseDaemonConfig({
            QStringLiteral("--workspace"), wsPath,
            QStringLiteral("--state-dir"), dir.filePath(QStringLiteral("state1")),
            QStringLiteral("--runtime-dir"), rtBase,
        });
        REQUIRE(parsed.ok);

        DaemonApplication first(parsed.config);
        QString err1;
        int code1 = kExitOk;
        REQUIRE(first.start(&err1, &code1));
        CHECK(first.state() == DaemonApplication::LifecycleState::Ready);

        DaemonApplication second(parsed.config);
        QString err2;
        int code2 = kExitOk;
        CHECK_FALSE(second.start(&err2, &code2));
        CHECK(code2 == kExitStartupError);
        CHECK(second.state() == DaemonApplication::LifecycleState::Failed);
    }

    SECTION("zincd process refuses ZINC_API_DISABLE=1 with kExitConfigError") {
        QProcess proc;
        auto env = cleanDaemonEnv(dir);
        env.insert(QStringLiteral("ZINC_API_DISABLE"), QStringLiteral("1"));
        proc.setProcessEnvironment(env);
        proc.start(QStringLiteral(ZINCD_BINARY_PATH), {
            QStringLiteral("--workspace"), wsPath,
            QStringLiteral("--runtime-dir"), rtBase,
        });
        REQUIRE(proc.waitForStarted(10000));
        REQUIRE(proc.waitForFinished(10000));
        CHECK(proc.exitCode() == kExitConfigError);
    }
}

TEST_CASE("SignalWatcher: delivers SIGTERM and SIGINT through self-pipe into Qt event loop", "[daemon][ownership]") {
    SignalWatcher watcher;
    if (!watcher.isInstalled()) {
        QString err;
        REQUIRE(watcher.install(&err));
    }
    REQUIRE(watcher.isInstalled());

    QSignalSpy spy(&watcher, &SignalWatcher::signalReceived);
    REQUIRE(spy.isValid());

#ifdef Q_OS_UNIX
    REQUIRE(::raise(SIGTERM) == 0);
    REQUIRE(QTest::qWaitFor([&]() { return spy.count() >= 1; }, 2000));
    CHECK(spy.at(0).at(0).toInt() == SIGTERM);

    REQUIRE(::raise(SIGINT) == 0);
    REQUIRE(QTest::qWaitFor([&]() { return spy.count() >= 2; }, 2000));
    CHECK(spy.at(1).at(0).toInt() == SIGINT);
#endif
}
