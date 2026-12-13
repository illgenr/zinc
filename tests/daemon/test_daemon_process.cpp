#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThread>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/stat.h>
#endif

#include "application/Dispatcher.hpp"
#include "application/Endpoint.hpp"
#include "application/Operations.hpp"
#include "daemon/DaemonConfig.hpp"
#include "ui/DataStore.hpp"
#include "ui/WorkspaceDirectory.hpp"
#include "ui/application/DataStoreServices.hpp"

namespace {

namespace ep = zinc::application::endpoint;
using namespace zinc::daemon;

struct ProcResult {
    int exitCode = -1;
    QByteArray stdoutBytes;
    QByteArray stderrBytes;
};

QProcessEnvironment headlessDaemonEnv(const QTemporaryDir& root) {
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
    env.insert(QStringLiteral("XDG_DATA_HOME"), root.filePath(QStringLiteral("xdg-data")));
    env.insert(QStringLiteral("ZINC_API_RUNTIME_DIR"), root.filePath(QStringLiteral("runtime")));
    env.insert(QStringLiteral("ZINC_SYNC_PORT"), QStringLiteral("0"));
    env.insert(QStringLiteral("ZINC_SYNC_DISABLE_DISCOVERY"), QStringLiteral("1"));
    return env;
}

QProcessEnvironment defaultDaemonEnv(const QTemporaryDir& root) {
    const QDir r(root.path());
    REQUIRE(r.mkpath(QStringLiteral("home")));
    REQUIRE(r.mkpath(QStringLiteral("xdg-config")));
    REQUIRE(r.mkpath(QStringLiteral("xdg-data")));
    REQUIRE(r.mkpath(QStringLiteral("xdg-runtime")));
    const QString runtimeDir = root.filePath(QStringLiteral("xdg-runtime"));
#ifdef Q_OS_UNIX
    REQUIRE(::chmod(QFile::encodeName(runtimeDir).constData(), 0700) == 0);
#endif

    auto env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("DISPLAY"));
    env.remove(QStringLiteral("WAYLAND_DISPLAY"));
    env.remove(QStringLiteral("QT_QPA_PLATFORM"));
    env.remove(QStringLiteral("ZINC_DB_PATH"));
    env.remove(QStringLiteral("ZINC_ATTACHMENTS_DIR"));
    env.remove(QStringLiteral("ZINC_WORKSPACE_PATH"));
    env.remove(QStringLiteral("ZINC_API_DISABLE"));
    env.remove(QStringLiteral("ZINC_API_RUNTIME_DIR"));
    env.remove(QStringLiteral("STATE_DIRECTORY"));
    env.insert(QStringLiteral("HOME"), root.filePath(QStringLiteral("home")));
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), root.filePath(QStringLiteral("xdg-config")));
    env.insert(QStringLiteral("XDG_DATA_HOME"), root.filePath(QStringLiteral("xdg-data")));
    env.insert(QStringLiteral("XDG_RUNTIME_DIR"), runtimeDir);
    env.insert(QStringLiteral("ZINC_SYNC_PORT"), QStringLiteral("0"));
    env.insert(QStringLiteral("ZINC_SYNC_DISABLE_DISCOVERY"), QStringLiteral("1"));
    return env;
}

QByteArray readAllFileBytes(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

void writeAllFileBytes(const QString& path, const QByteArray& bytes) {
    QFileInfo info(path);
    REQUIRE(QDir().mkpath(info.absolutePath()));
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(file.write(bytes) == bytes.size());
    file.close();
}

ProcResult runProcess(const QString& binary,
                      const QStringList& args,
                      const QProcessEnvironment& env,
                      const QByteArray& stdinData = {},
                      int timeoutMs = 30000) {
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(binary, args);
    REQUIRE(proc.waitForStarted(10000));
    if (!stdinData.isEmpty()) {
        proc.write(stdinData);
    }
    proc.closeWriteChannel();
    REQUIRE(proc.waitForFinished(timeoutMs));
    return ProcResult{proc.exitCode(), proc.readAllStandardOutput(), proc.readAllStandardError()};
}

QJsonObject parseJsonObject(const QByteArray& bytes) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(bytes, &err);
    INFO("JSON parse error: " << err.errorString().toStdString() << " payload=" << bytes.toStdString());
    REQUIRE(err.error == QJsonParseError::NoError);
    REQUIRE(doc.isObject());
    return doc.object();
}

QJsonObject callApi(const QString& workspace,
                    const QString& runtimeBase,
                    const QProcessEnvironment& env,
                    const QString& id,
                    const QString& method,
                    const QJsonObject& params = {},
                    int* exitCodeOut = nullptr) {
    const QJsonObject req{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), method},
        {QStringLiteral("params"), params},
    };
    const QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact);
    const auto res = runProcess(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), workspace, QStringLiteral("--runtime-dir"), runtimeBase, QStringLiteral("api")},
        env,
        payload);
    if (exitCodeOut) {
        *exitCodeOut = res.exitCode;
    }
    return parseJsonObject(res.stdoutBytes);
}

QJsonObject callDefaultApi(const QProcessEnvironment& env,
                          const QString& id,
                          const QString& method,
                          const QJsonObject& params = {},
                          int* exitCodeOut = nullptr,
                          const QStringList& globalArgs = {}) {
    const QJsonObject req{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), method},
        {QStringLiteral("params"), params},
    };
    const QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact);
    QStringList args = globalArgs;
    args.append(QStringLiteral("api"));
    const auto res = runProcess(QStringLiteral(ZINCCTL_BINARY_PATH), args, env, payload);
    if (exitCodeOut) {
        *exitCodeOut = res.exitCode;
    }
    return parseJsonObject(res.stdoutBytes);
}

QJsonObject waitDefaultReady(QProcess* proc,
                             const QProcessEnvironment& env,
                             int timeoutMs = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (proc && proc->state() == QProcess::NotRunning) {
            FAIL("zincd exited prematurely with code " << proc->exitCode()
                 << " stderr=" << proc->readAllStandardError().toStdString());
        }
        const auto res = runProcess(
            QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("status"), QStringLiteral("--json")},
            env);
        if (res.exitCode == 0) {
            const auto obj = parseJsonObject(res.stdoutBytes);
            if (obj.value(QStringLiteral("ready")).toBool()) {
                return obj;
            }
        }
        QThread::msleep(50);
    }
    FAIL("Timed out waiting for default zincd to become ready");
    return {};
}

void stopDefaultWait(QProcess* proc,
                     const QProcessEnvironment& env,
                     int timeoutMs = 15000) {
    if (!proc || proc->state() == QProcess::NotRunning) {
        return;
    }
    const auto res = runProcess(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("stop"), QStringLiteral("--wait")},
        env);
    REQUIRE(res.exitCode == 0);
    REQUIRE(proc->waitForFinished(timeoutMs));
    CHECK(proc->exitCode() == 0);
}

class DefaultDaemonRunner {
public:
    explicit DefaultDaemonRunner(QProcessEnvironment env)
        : env_(std::move(env)) {}

    ~DefaultDaemonRunner() {
        stopOrKill();
    }

    DefaultDaemonRunner(const DefaultDaemonRunner&) = delete;
    DefaultDaemonRunner& operator=(const DefaultDaemonRunner&) = delete;

    void start(const QStringList& extraArgs = {}) {
        stopOrKill();
        proc_ = std::make_unique<QProcess>();
        proc_->setProcessEnvironment(env_);
        proc_->start(QStringLiteral(ZINCD_BINARY_PATH), extraArgs);
        REQUIRE(proc_->waitForStarted(10000));
    }

    QJsonObject waitReady(int timeoutMs = 15000) {
        return waitDefaultReady(proc_.get(), env_, timeoutMs);
    }

    void stopWait(int timeoutMs = 15000) {
        stopDefaultWait(proc_.get(), env_, timeoutMs);
    }

    void stopOrKill() {
        if (!proc_) {
            return;
        }
        if (proc_->state() != QProcess::NotRunning) {
            proc_->terminate();
            if (!proc_->waitForFinished(5000)) {
                proc_->kill();
                proc_->waitForFinished(5000);
            }
        }
        proc_.reset();
    }

    QProcess* process() const { return proc_.get(); }

private:
    QProcessEnvironment env_;
    std::unique_ptr<QProcess> proc_;
};

class DaemonRunner {
public:
    DaemonRunner(const QString& workspace,
                 const QString& stateDir,
                 const QString& runtimeBase,
                 QProcessEnvironment env)
        : workspace_(workspace)
        , stateDir_(stateDir)
        , runtimeBase_(runtimeBase)
        , env_(std::move(env)) {}

    ~DaemonRunner() {
        stopOrKill();
    }

    DaemonRunner(const DaemonRunner&) = delete;
    DaemonRunner& operator=(const DaemonRunner&) = delete;

    void start(const QStringList& extraArgs = {}) {
        stopOrKill();
        proc_ = std::make_unique<QProcess>();
        proc_->setProcessEnvironment(env_);
        QStringList args{
            QStringLiteral("--workspace"), workspace_,
            QStringLiteral("--state-dir"), stateDir_,
            QStringLiteral("--runtime-dir"), runtimeBase_,
        };
        args.append(extraArgs);
        proc_->start(QStringLiteral(ZINCD_BINARY_PATH), args);
        REQUIRE(proc_->waitForStarted(10000));
    }

    QJsonObject waitReady(int timeoutMs = 15000) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            if (proc_ && proc_->state() == QProcess::NotRunning) {
                FAIL("zincd exited prematurely with code " << proc_->exitCode()
                     << " stderr=" << proc_->readAllStandardError().toStdString());
            }
            const auto res = runProcess(
                QStringLiteral(ZINCCTL_BINARY_PATH),
                {QStringLiteral("--workspace"), workspace_, QStringLiteral("--runtime-dir"), runtimeBase_, QStringLiteral("status"), QStringLiteral("--json")},
                env_);
            if (res.exitCode == 0) {
                const auto obj = parseJsonObject(res.stdoutBytes);
                if (obj.value(QStringLiteral("ready")).toBool()) {
                    return obj;
                }
            }
            QThread::msleep(50);
        }
        FAIL("Timed out waiting for zincd to become ready");
        return {};
    }

    void stopWait(int timeoutMs = 15000) {
        if (!proc_ || proc_->state() == QProcess::NotRunning) {
            return;
        }
        const auto res = runProcess(
            QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("--workspace"), workspace_, QStringLiteral("--runtime-dir"), runtimeBase_, QStringLiteral("stop"), QStringLiteral("--wait")},
            env_);
        REQUIRE(res.exitCode == 0);
        REQUIRE(proc_->waitForFinished(timeoutMs));
        CHECK(proc_->exitCode() == 0);
    }

    void stopOrKill() {
        if (!proc_) {
            return;
        }
        if (proc_->state() != QProcess::NotRunning) {
            proc_->terminate();
            if (!proc_->waitForFinished(5000)) {
                proc_->kill();
                proc_->waitForFinished(5000);
            }
        }
        proc_.reset();
    }

    QProcess* process() const { return proc_.get(); }

private:
    QString workspace_;
    QString stateDir_;
    QString runtimeBase_;
    QProcessEnvironment env_;
    std::unique_ptr<QProcess> proc_;
};

} // namespace

TEST_CASE("Process: workspace initialization and refusal of uninitialized workspace", "[daemon][process]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessDaemonEnv(dir);
    const QString rtBase = dir.filePath(QStringLiteral("rt"));

    const QString missingWs = dir.filePath(QStringLiteral("missing-ws"));
    const auto missingRun = runProcess(
        QStringLiteral(ZINCD_BINARY_PATH),
        {QStringLiteral("--workspace"), missingWs, QStringLiteral("--runtime-dir"), rtBase},
        env);
    CHECK(missingRun.exitCode == kExitStartupError);
    CHECK_FALSE(QFileInfo::exists(missingWs));

    const QString uninitWs = dir.filePath(QStringLiteral("uninit-ws"));
    REQUIRE(QDir().mkpath(uninitWs));
    const QString uninitState = dir.filePath(QStringLiteral("uninit-state"));
    const auto uninitRunWithState = runProcess(
        QStringLiteral(ZINCD_BINARY_PATH),
        {QStringLiteral("--workspace"), uninitWs, QStringLiteral("--state-dir"), uninitState, QStringLiteral("--runtime-dir"), rtBase},
        env);
    CHECK(uninitRunWithState.exitCode == kExitStartupError);
    CHECK_FALSE(QFileInfo::exists(QDir(uninitWs).filePath(QStringLiteral(".zinc"))));
    CHECK_FALSE(QFileInfo::exists(QDir(uninitWs).filePath(QStringLiteral(".zinc/zinc.db"))));

    const auto uninitRun = runProcess(
        QStringLiteral(ZINCD_BINARY_PATH),
        {QStringLiteral("--workspace"), uninitWs, QStringLiteral("--runtime-dir"), rtBase},
        env);
    CHECK(uninitRun.exitCode == kExitStartupError);
    CHECK_FALSE(QFileInfo::exists(QDir(uninitWs).filePath(QStringLiteral(".zinc"))));
    CHECK_FALSE(QFileInfo::exists(QDir(uninitWs).filePath(QStringLiteral(".zinc/workspace.json"))));
    CHECK_FALSE(QFileInfo::exists(QDir(uninitWs).filePath(QStringLiteral(".zinc/zinc.db"))));

    const QString initWs = dir.filePath(QStringLiteral("new-ws"));
    const auto initRun = runProcess(
        QStringLiteral(ZINCD_BINARY_PATH),
        {QStringLiteral("--init-workspace"), initWs},
        env);
    REQUIRE(initRun.exitCode == kExitOk);
    CHECK(QFileInfo::exists(QDir(initWs).filePath(QStringLiteral(".zinc/workspace.json"))));
    CHECK(QFileInfo::exists(QDir(initWs).filePath(QStringLiteral(".zinc/zinc.db"))));
}

TEST_CASE("Process: symlink workspace, status schema, private runtime permissions, API operations, restart persistence, and offline refusal", "[daemon][process]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessDaemonEnv(dir);
    const QString rtBase = dir.filePath(QStringLiteral("rt"));
    const QString stateDir = dir.filePath(QStringLiteral("state"));
    const QString realWs = dir.filePath(QStringLiteral("real-ws"));

    const auto initRun = runProcess(
        QStringLiteral(ZINCD_BINARY_PATH),
        {QStringLiteral("--init-workspace"), realWs},
        env);
    REQUIRE(initRun.exitCode == kExitOk);

    QString daemonWs = realWs;
#ifdef Q_OS_UNIX
    const QString linkWs = dir.filePath(QStringLiteral("ws-symlink"));
    REQUIRE(QFile::link(realWs, linkWs));
    daemonWs = linkWs;
#endif

    DaemonRunner daemon(daemonWs, stateDir, rtBase, env);
    daemon.start();
    const QJsonObject status = daemon.waitReady();

    // Verify status JSON schema and ensure no document content or secrets leak.
    const QSet<QString> expectedTopKeys{
        QStringLiteral("version"), QStringLiteral("pid"), QStringLiteral("state"),
        QStringLiteral("ready"), QStringLiteral("uptimeMs"), QStringLiteral("workspace"),
        QStringLiteral("api"), QStringLiteral("sync"), QStringLiteral("exports"),
    };
    const QStringList actualKeysList = status.keys();
    CHECK(QSet<QString>(actualKeysList.begin(), actualKeysList.end()) == expectedTopKeys);
    CHECK(status.value(QStringLiteral("version")).toString() == QStringLiteral(ZINC_APP_VERSION));
    CHECK(status.value(QStringLiteral("pid")).toInteger() > 0);
    CHECK(status.value(QStringLiteral("state")).toString() == QStringLiteral("ready"));
    CHECK(status.value(QStringLiteral("ready")).toBool() == true);
    CHECK(status.value(QStringLiteral("uptimeMs")).toInteger() >= 0);

    const QJsonObject wsObj = status.value(QStringLiteral("workspace")).toObject();
    CHECK(wsObj.value(QStringLiteral("path")).toString() == ep::canonicalWorkspacePath(realWs));
    CHECK_FALSE(wsObj.value(QStringLiteral("storageId")).toString().isEmpty());
    CHECK(wsObj.value(QStringLiteral("schemaVersion")).toInt() > 0);

    const QJsonObject apiObj = status.value(QStringLiteral("api")).toObject();
    CHECK(apiObj.value(QStringLiteral("serving")).toBool() == true);
    const QString scopeKey = apiObj.value(QStringLiteral("scopeKey")).toString();
    CHECK_FALSE(scopeKey.isEmpty());
    const QString apiSocket = apiObj.value(QStringLiteral("socket")).toString();
    CHECK_FALSE(apiSocket.isEmpty());

    const QJsonObject syncObj = status.value(QStringLiteral("sync")).toObject();
    CHECK(syncObj.value(QStringLiteral("enabled")).toBool() == false);

    // Verify private socket directory permissions (0700) and socket files exist under <runtimeDir>/zinc-api/.
    const QString runtimeApiDir = QDir(rtBase).filePath(QStringLiteral("zinc-api"));
#ifdef Q_OS_UNIX
    struct stat st {};
    REQUIRE(::lstat(QFile::encodeName(runtimeApiDir).constData(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0700);
    CHECK(QFileInfo::exists(QDir(runtimeApiDir).filePath(QStringLiteral("a-%1.s").arg(scopeKey))));
    CHECK(QFileInfo::exists(QDir(runtimeApiDir).filePath(QStringLiteral("c-%1.s").arg(scopeKey))));
    CHECK(QFileInfo::exists(QDir(runtimeApiDir).filePath(QStringLiteral("a-%1.lock").arg(scopeKey))));
#endif

    // Repeated zincctl api calls against the same daemon using real workspace path.
    int apiExit = -1;
    const QJsonObject describeResp = callApi(realWs, rtBase, env, QStringLiteral("req-1"), QStringLiteral("api.describe"), {}, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(describeResp.value(QStringLiteral("ok")).toBool());
    const QJsonObject descRes = describeResp.value(QStringLiteral("result")).toObject();
    CHECK(descRes.value(QStringLiteral("mode")).toString() == QStringLiteral("headless"));
    const QJsonArray caps = descRes.value(QStringLiteral("capabilities")).toArray();
    CHECK_FALSE(caps.contains(QJsonValue(QStringLiteral("ui.navigate"))));

    bool foundPagesOpen = false;
    for (const auto& val : descRes.value(QStringLiteral("operations")).toArray()) {
        const auto op = val.toObject();
        if (op.value(QStringLiteral("name")).toString() == QLatin1String("pages.open")) {
            foundPagesOpen = true;
            CHECK(op.value(QStringLiteral("requiresUi")).toBool() == true);
            CHECK(op.value(QStringLiteral("available")).toBool() == false);
        }
    }
    CHECK(foundPagesOpen);

    // Create notebook and page via API.
    const QJsonObject nbResp = callApi(
        realWs, rtBase, env, QStringLiteral("req-2"), QStringLiteral("notebooks.create"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Daemon Notebook")}}, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(nbResp.value(QStringLiteral("ok")).toBool());
    const QString notebookId = nbResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("notebookId")).toString();
    REQUIRE_FALSE(notebookId.isEmpty());

    const QJsonObject pageResp = callApi(
        realWs, rtBase, env, QStringLiteral("req-3"), QStringLiteral("pages.create"),
        QJsonObject{{QStringLiteral("title"), QStringLiteral("Daemon Page")}, {QStringLiteral("notebookId"), notebookId}}, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(pageResp.value(QStringLiteral("ok")).toBool());
    const QString pageId = pageResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(pageId.isEmpty());

    // Calling pages.open through zincctl api fails cleanly in headless mode.
    const QJsonObject openApiResp = callApi(
        realWs, rtBase, env, QStringLiteral("req-open"), QStringLiteral("pages.open"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    CHECK(apiExit != 0);
    CHECK_FALSE(openApiResp.value(QStringLiteral("ok")).toBool());
    const QString openErrCode = openApiResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    CHECK((openErrCode == QLatin1String("permission-denied") || openErrCode == QLatin1String("ui-required")));

    // Set initial markdown, list blocks, and insert a block via blocks.insert.
    const QJsonObject getEmpty = callApi(
        realWs, rtBase, env, QStringLiteral("req-4"), QStringLiteral("pages.get"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString rev0 = getEmpty.value(QStringLiteral("result")).toObject().value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();

    const QJsonObject setMd = callApi(
        realWs, rtBase, env, QStringLiteral("req-5"), QStringLiteral("pages.setMarkdown"),
        QJsonObject{
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("expectedRevision"), rev0},
            {QStringLiteral("markdown"), QStringLiteral("Initial daemon paragraph")},
            {QStringLiteral("flush"), true},
        }, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(setMd.value(QStringLiteral("ok")).toBool());
    const QString rev1 = setMd.value(QStringLiteral("result")).toObject().value(QStringLiteral("revision")).toString();

    const QJsonObject listedBlocks = callApi(
        realWs, rtBase, env, QStringLiteral("req-6"), QStringLiteral("blocks.list"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QJsonArray blocksArr = listedBlocks.value(QStringLiteral("result")).toObject().value(QStringLiteral("blocks")).toArray();
    REQUIRE_FALSE(blocksArr.isEmpty());
    const QString firstHandle = blocksArr.at(0).toObject().value(QStringLiteral("handle")).toString();

    const QJsonObject inserted = callApi(
        realWs, rtBase, env, QStringLiteral("req-7"), QStringLiteral("blocks.insert"),
        QJsonObject{
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("position"), QStringLiteral("after")},
            {QStringLiteral("target"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("block")}, {QStringLiteral("handle"), firstHandle}}},
            {QStringLiteral("expectedRevision"), rev1},
            {QStringLiteral("blocks"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("Inserted searchable token xylophone42")}}}},
            {QStringLiteral("flush"), true},
        }, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(inserted.value(QStringLiteral("ok")).toBool());

    const QJsonObject getAfter = callApi(
        realWs, rtBase, env, QStringLiteral("req-8"), QStringLiteral("pages.get"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString mdAfter = getAfter.value(QStringLiteral("result")).toObject().value(QStringLiteral("markdown")).toString();
    CHECK(mdAfter.contains(QStringLiteral("Initial daemon paragraph")));
    CHECK(mdAfter.contains(QStringLiteral("xylophone42")));

    const QJsonObject exportResp = callApi(
        realWs, rtBase, env, QStringLiteral("req-9"), QStringLiteral("pages.export"),
        QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("format"), QStringLiteral("markdown")}}, &apiExit);
    REQUIRE(apiExit == 0);
    CHECK(exportResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("content")).toString().contains(QStringLiteral("xylophone42")));

    const QJsonObject searchResp = callApi(
        realWs, rtBase, env, QStringLiteral("req-10"), QStringLiteral("pages.search"),
        QJsonObject{{QStringLiteral("query"), QStringLiteral("xylophone42")}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QJsonArray searchHits = searchResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("results")).toArray();
    REQUIRE(searchHits.size() == 1);
    CHECK(searchHits.at(0).toObject().value(QStringLiteral("pageId")).toString() == pageId);

    // Template creation & expansion via API.
    const QJsonObject tmplCreate = callApi(
        realWs, rtBase, env, QStringLiteral("req-11"), QStringLiteral("pages.create"),
        QJsonObject{
            {QStringLiteral("title"), QStringLiteral("Standup Template")},
            {QStringLiteral("notebookId"), QStringLiteral("00000000-0000-0000-0000-000000000002")},
        }, &apiExit);
    REQUIRE(apiExit == 0);
    const QString tmplId = tmplCreate.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();
    const QString tmplRev = callApi(realWs, rtBase, env, QStringLiteral("req-12"), QStringLiteral("pages.get"),
                                    QJsonObject{{QStringLiteral("pageId"), tmplId}}).value(QStringLiteral("result")).toObject().value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();
    callApi(realWs, rtBase, env, QStringLiteral("req-13"), QStringLiteral("pages.setMarkdown"),
            QJsonObject{{QStringLiteral("pageId"), tmplId}, {QStringLiteral("expectedRevision"), tmplRev},
                        {QStringLiteral("markdown"), QStringLiteral("Notes for %title")}, {QStringLiteral("flush"), true}}, &apiExit);
    REQUIRE(apiExit == 0);

    const QJsonObject tmplList = callApi(realWs, rtBase, env, QStringLiteral("req-14"), QStringLiteral("templates.list"), {}, &apiExit);
    REQUIRE(apiExit == 0);
    CHECK(tmplList.value(QStringLiteral("result")).toObject().value(QStringLiteral("total")).toInt() >= 1);

    const QJsonObject fromTmpl = callApi(
        realWs, rtBase, env, QStringLiteral("req-15"), QStringLiteral("pages.createFromTemplate"),
        QJsonObject{
            {QStringLiteral("templatePageId"), tmplId},
            {QStringLiteral("title"), QStringLiteral("Friday Sync")},
            {QStringLiteral("notebookId"), notebookId},
            {QStringLiteral("expandMacros"), true},
        }, &apiExit);
    REQUIRE(apiExit == 0);
    const QString expandedPageId = fromTmpl.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();
    const QJsonObject expandedGet = callApi(realWs, rtBase, env, QStringLiteral("req-16"), QStringLiteral("pages.get"),
                                            QJsonObject{{QStringLiteral("pageId"), expandedPageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    CHECK(expandedGet.value(QStringLiteral("result")).toObject().value(QStringLiteral("markdown")).toString() == QStringLiteral("Notes for Friday Sync"));

    // Stop daemon and verify zincctl api refuses to fall back to direct storage access.
    daemon.stopWait();

    const QJsonObject offlineApi = callApi(
        realWs, rtBase, env, QStringLiteral("req-offline"), QStringLiteral("tree.get"), {}, &apiExit);
    CHECK(apiExit == 3);
    CHECK_FALSE(offlineApi.value(QStringLiteral("ok")).toBool());
    CHECK(offlineApi.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString() == QStringLiteral("workspace-unavailable"));
    CHECK(offlineApi.value(QStringLiteral("error")).toObject().value(QStringLiteral("details")).toObject().value(QStringLiteral("reason")).toString() == QStringLiteral("no-owner"));

    // Restart daemon and verify all mutations survived.
    daemon.start();
    daemon.waitReady();

    const QJsonObject getAfterRestart = callApi(
        realWs, rtBase, env, QStringLiteral("req-17"), QStringLiteral("pages.get"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    CHECK(getAfterRestart.value(QStringLiteral("result")).toObject().value(QStringLiteral("markdown")).toString().contains(QStringLiteral("xylophone42")));

    const QJsonObject searchAfterRestart = callApi(
        realWs, rtBase, env, QStringLiteral("req-18"), QStringLiteral("pages.search"),
        QJsonObject{{QStringLiteral("query"), QStringLiteral("xylophone42")}}, &apiExit);
    REQUIRE(apiExit == 0);
    CHECK(searchAfterRestart.value(QStringLiteral("result")).toObject().value(QStringLiteral("results")).toArray().size() == 1);

    daemon.stopWait();

    // Verify pagesOpen fails with ui-required in headless DataStoreServices context when ui.navigate is granted.
    {
        zinc::ui::DataStore checkStore;
        REQUIRE(checkStore.openExistingWorkspaceDirectory(QUrl::fromLocalFile(realWs)));
        zinc::ui::DataStoreServices services(checkStore, nullptr);
        auto ctx = services.context(false);
        CHECK_FALSE(ctx.services.hasUi);
        CHECK(ctx.services.mode == QStringLiteral("headless"));
        ctx.capabilities.insert(zinc::application::capability::kUiNavigate);
        const auto openResult = zinc::application::pagesOpen(ctx, zinc::application::OpenPageArgs{pageId, false});
        REQUIRE(openResult.is_err());
        CHECK(openResult.unwrap_err().code == zinc::application::ErrorCode::UiRequired);
    }
}

TEST_CASE("Process: duplicate zincd fails cleanly, SIGTERM exits 0, and occupied sync port fails startup without fallback", "[daemon][process]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessDaemonEnv(dir);
    const QString rtBase = dir.filePath(QStringLiteral("rt"));
    const QString stateDir = dir.filePath(QStringLiteral("state"));
    const QString ws = dir.filePath(QStringLiteral("ws"));

    REQUIRE(runProcess(QStringLiteral(ZINCD_BINARY_PATH), {QStringLiteral("--init-workspace"), ws}, env).exitCode == kExitOk);

    SECTION("duplicate zincd fails with exit 3 while primary continues serving; SIGTERM exits 0") {
        DaemonRunner primary(ws, stateDir, rtBase, env);
        primary.start();
        primary.waitReady();

        const auto dup = runProcess(
            QStringLiteral(ZINCD_BINARY_PATH),
            {QStringLiteral("--workspace"), ws, QStringLiteral("--state-dir"), stateDir, QStringLiteral("--runtime-dir"), rtBase},
            env);
        CHECK(dup.exitCode == kExitStartupError);

        int apiExit = -1;
        const auto ping = callApi(ws, rtBase, env, QStringLiteral("dup-check"), QStringLiteral("api.describe"), {}, &apiExit);
        CHECK(apiExit == 0);
        CHECK(ping.value(QStringLiteral("ok")).toBool());

#ifdef Q_OS_UNIX
        const qint64 pid = primary.process()->processId();
        REQUIRE(pid > 0);
        REQUIRE(::kill(static_cast<pid_t>(pid), SIGTERM) == 0);
#else
        primary.process()->terminate();
#endif
        REQUIRE(primary.process()->waitForFinished(10000));
        CHECK(primary.process()->exitCode() == 0);
    }

    SECTION("occupied sync port fails startup with exit 3 without silent fallback") {
        QTcpServer blocker;
        if (!blocker.listen(QHostAddress::LocalHost, 0)) {
            SKIP("TCP listen not permitted in this environment");
        }
        const int occupiedPort = blocker.serverPort();
        REQUIRE(occupiedPort > 0);

        const auto failed = runProcess(
            QStringLiteral(ZINCD_BINARY_PATH),
            {
                QStringLiteral("--workspace"), ws,
                QStringLiteral("--state-dir"), stateDir,
                QStringLiteral("--runtime-dir"), rtBase,
                QStringLiteral("--sync"),
                QStringLiteral("--sync-bind"), QStringLiteral("127.0.0.1"),
                QStringLiteral("--sync-port"), QString::number(occupiedPort),
                QStringLiteral("--no-sync-discovery"),
            },
            env);
        CHECK(failed.exitCode == kExitStartupError);
    }
}

TEST_CASE("Process: default workspace startup, matching default endpoints, and restart persistence", "[daemon][process]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = defaultDaemonEnv(dir);
    const QString expectedWs = ep::canonicalWorkspacePath(dir.filePath(QStringLiteral("xdg-data/zincd/workspace")));

    DefaultDaemonRunner daemon(env);
    daemon.start();
    const QJsonObject status = daemon.waitReady();

    // Workspace directory created with private permissions (0700) and valid layout.
#ifdef Q_OS_UNIX
    struct stat st {};
    REQUIRE(::lstat(QFile::encodeName(expectedWs).constData(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0700);
#endif
    CHECK(QFileInfo::exists(QDir(expectedWs).filePath(QStringLiteral(".zinc/workspace.json"))));
    CHECK(QFileInfo::exists(QDir(expectedWs).filePath(QStringLiteral(".zinc/zinc.db"))));

    // Verify default status matches expected canonical workspace.
    CHECK(status.value(QStringLiteral("ready")).toBool() == true);
    const QJsonObject wsObj = status.value(QStringLiteral("workspace")).toObject();
    CHECK(wsObj.value(QStringLiteral("path")).toString() == expectedWs);
    const QString storageId = wsObj.value(QStringLiteral("storageId")).toString();
    REQUIRE_FALSE(storageId.isEmpty());

    // Default zincctl api succeeds without any workspace/runtime flags.
    int apiExit = -1;
    const QJsonObject descResp = callDefaultApi(env, QStringLiteral("def-1"), QStringLiteral("api.describe"), {}, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(descResp.value(QStringLiteral("ok")).toBool());
    CHECK(descResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("mode")).toString() == QStringLiteral("headless"));

    const QJsonObject nbResp = callDefaultApi(
        env, QStringLiteral("def-2"), QStringLiteral("notebooks.create"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Default Notebook")}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString notebookId = nbResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("notebookId")).toString();
    REQUIRE_FALSE(notebookId.isEmpty());

    const QJsonObject pageResp = callDefaultApi(
        env, QStringLiteral("def-3"), QStringLiteral("pages.create"),
        QJsonObject{{QStringLiteral("title"), QStringLiteral("Default Page")}, {QStringLiteral("notebookId"), notebookId}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString pageId = pageResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(pageId.isEmpty());

    const QJsonObject getEmpty = callDefaultApi(
        env, QStringLiteral("def-4"), QStringLiteral("pages.get"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString rev0 = getEmpty.value(QStringLiteral("result")).toObject().value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();

    const QJsonObject setMd = callDefaultApi(
        env, QStringLiteral("def-5"), QStringLiteral("pages.setMarkdown"),
        QJsonObject{
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("expectedRevision"), rev0},
            {QStringLiteral("markdown"), QStringLiteral("Persisted default daemon note")},
            {QStringLiteral("flush"), true},
        }, &apiExit);
    REQUIRE(apiExit == 0);
    REQUIRE(setMd.value(QStringLiteral("ok")).toBool());

    // pages.open fails cleanly in headless mode.
    const QJsonObject openResp = callDefaultApi(
        env, QStringLiteral("def-open"), QStringLiteral("pages.open"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    CHECK(apiExit != 0);
    CHECK_FALSE(openResp.value(QStringLiteral("ok")).toBool());
    const QString openCode = openResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    CHECK((openCode == QLatin1String("permission-denied") || openCode == QLatin1String("ui-required")));

    // Stop cleanly and verify offline api refusal.
    daemon.stopWait();

    const QJsonObject offlineResp = callDefaultApi(env, QStringLiteral("def-off"), QStringLiteral("tree.get"), {}, &apiExit);
    CHECK(apiExit == 3);
    CHECK_FALSE(offlineResp.value(QStringLiteral("ok")).toBool());
    CHECK(offlineResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString() == QStringLiteral("workspace-unavailable"));
    CHECK(offlineResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("details")).toObject().value(QStringLiteral("reason")).toString() == QStringLiteral("no-owner"));

    // Restart with no flags: reopens existing default workspace preserving storageId and data.
    daemon.start();
    const QJsonObject restartStatus = daemon.waitReady();
    CHECK(restartStatus.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("path")).toString() == expectedWs);
    CHECK(restartStatus.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("storageId")).toString() == storageId);

    const QJsonObject afterRestart = callDefaultApi(
        env, QStringLiteral("def-6"), QStringLiteral("pages.get"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    CHECK(afterRestart.value(QStringLiteral("result")).toObject().value(QStringLiteral("markdown")).toString()
          == QStringLiteral("Persisted default daemon note"));

    daemon.stopWait();
}

TEST_CASE("Process: HOME fallback for default workspace and zincctl precedence", "[daemon][process]") {
    SECTION("XDG_DATA_HOME unset falls back to HOME and zincctl respects --workspace > ZINC_WORKSPACE_PATH > default") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        auto env = defaultDaemonEnv(dir);
        env.remove(QStringLiteral("XDG_DATA_HOME"));
        const QString expectedWs = ep::canonicalWorkspacePath(dir.filePath(QStringLiteral("home/.local/share/zincd/workspace")));

        DefaultDaemonRunner daemon(env);
        daemon.start();
        const QJsonObject status = daemon.waitReady();
        CHECK(status.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("path")).toString() == expectedWs);

        // ZINC_WORKSPACE_PATH pointing elsewhere does not hit the default daemon.
        auto otherEnv = env;
        otherEnv.insert(QStringLiteral("ZINC_WORKSPACE_PATH"), dir.filePath(QStringLiteral("other-ws")));
        const auto missRes = runProcess(
            QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("status"), QStringLiteral("--json")},
            otherEnv);
        CHECK(missRes.exitCode == kExitStartupError);

        // --workspace overrides ZINC_WORKSPACE_PATH and reaches the default daemon.
        const auto hitRes = runProcess(
            QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("--workspace"), expectedWs, QStringLiteral("status"), QStringLiteral("--json")},
            otherEnv);
        REQUIRE(hitRes.exitCode == kExitOk);
        const QJsonObject hitObj = parseJsonObject(hitRes.stdoutBytes);
        CHECK(hitObj.value(QStringLiteral("ready")).toBool() == true);
        CHECK(hitObj.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("path")).toString() == expectedWs);

        daemon.stopWait();
    }

    SECTION("XDG_DATA_HOME empty falls back to HOME") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        auto env = defaultDaemonEnv(dir);
        env.insert(QStringLiteral("XDG_DATA_HOME"), QString());
        const QString expectedWs = ep::canonicalWorkspacePath(dir.filePath(QStringLiteral("home/.local/share/zincd/workspace")));

        DefaultDaemonRunner daemon(env);
        daemon.start();
        const QJsonObject status = daemon.waitReady();
        CHECK(status.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("path")).toString() == expectedWs);
        daemon.stopWait();
    }
}

TEST_CASE("Process: concurrent first startup on empty default workspace", "[daemon][process]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = defaultDaemonEnv(dir);

    QProcess p1;
    QProcess p2;
    p1.setProcessEnvironment(env);
    p2.setProcessEnvironment(env);
    p1.start(QStringLiteral(ZINCD_BINARY_PATH), {});
    p2.start(QStringLiteral(ZINCD_BINARY_PATH), {});
    REQUIRE(p1.waitForStarted(10000));
    REQUIRE(p2.waitForStarted(10000));

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 15000
           && p1.state() != QProcess::NotRunning
           && p2.state() != QProcess::NotRunning) {
        p1.waitForFinished(25);
        if (p1.state() != QProcess::NotRunning) {
            p2.waitForFinished(25);
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    const bool p1Exited = (p1.state() == QProcess::NotRunning);
    const bool p2Exited = (p2.state() == QProcess::NotRunning);
    REQUIRE((p1Exited || p2Exited));
    CHECK_FALSE((p1Exited && p2Exited));

    QProcess* winner = p1Exited ? &p2 : &p1;
    QProcess* loser = p1Exited ? &p1 : &p2;
    CHECK(loser->exitCode() == kExitStartupError);

    const QJsonObject status = waitDefaultReady(winner, env);
    CHECK(status.value(QStringLiteral("ready")).toBool() == true);

    int apiExit = -1;
    const QJsonObject desc = callDefaultApi(env, QStringLiteral("race-1"), QStringLiteral("api.describe"), {}, &apiExit);
    CHECK(apiExit == 0);
    CHECK(desc.value(QStringLiteral("ok")).toBool());

    stopDefaultWait(winner, env);
}

TEST_CASE("Process: retry default startup after interrupted initialization", "[daemon][process]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = defaultDaemonEnv(dir);
    const QString defaultWs = dir.filePath(QStringLiteral("xdg-data/zincd/workspace"));
    const QString dbPath = QDir(defaultWs).filePath(QStringLiteral(".zinc/zinc.db"));

    QString expectedStorageId;
    {
        REQUIRE(QDir().mkpath(defaultWs));
        QString wsErr;
        auto wsDir = zinc::ui::WorkspaceDirectory::open(
            defaultWs, wsErr, false, zinc::ui::WorkspaceDirectory::OpenMode::CreateOrOpen);
        INFO("WorkspaceDirectory::open error: " << wsErr.toStdString());
        REQUIRE(wsDir != nullptr);
        expectedStorageId = wsDir->storageId();
        REQUIRE_FALSE(expectedStorageId.isEmpty());
    }
    REQUIRE_FALSE(QFileInfo::exists(dbPath));

    DefaultDaemonRunner daemon(env);
    daemon.start();
    const QJsonObject status = daemon.waitReady();
    CHECK(QFileInfo::exists(dbPath));
    CHECK(status.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("storageId")).toString() == expectedStorageId);

    int apiExit = -1;
    const QJsonObject desc = callDefaultApi(env, QStringLiteral("retry-1"), QStringLiteral("api.describe"), {}, &apiExit);
    CHECK(apiExit == 0);
    CHECK(desc.value(QStringLiteral("ok")).toBool());

    daemon.stopWait();
}

TEST_CASE("Process: invalid default workspace handling preserves existing data", "[daemon][process]") {
    SECTION("regular file at default workspace path") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        const auto env = defaultDaemonEnv(dir);
        const QString defaultWs = dir.filePath(QStringLiteral("xdg-data/zincd/workspace"));
        const QByteArray payload("not-a-directory");
        writeAllFileBytes(defaultWs, payload);

        const auto res = runProcess(QStringLiteral(ZINCD_BINARY_PATH), {}, env);
        CHECK(res.exitCode == kExitStartupError);
        CHECK(readAllFileBytes(defaultWs) == payload);
    }

    SECTION("corrupt .zinc/workspace.json") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        const auto env = defaultDaemonEnv(dir);
        const QString wsJson = dir.filePath(QStringLiteral("xdg-data/zincd/workspace/.zinc/workspace.json"));
        const QByteArray payload("{not valid json");
        writeAllFileBytes(wsJson, payload);

        const auto res = runProcess(QStringLiteral(ZINCD_BINARY_PATH), {}, env);
        CHECK(res.exitCode == kExitStartupError);
        CHECK(readAllFileBytes(wsJson) == payload);
    }

    SECTION(".zinc/zinc.db without workspace.json") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        const auto env = defaultDaemonEnv(dir);
        const QString dbPath = dir.filePath(QStringLiteral("xdg-data/zincd/workspace/.zinc/zinc.db"));
        const QByteArray payload("existing-db-bytes");
        writeAllFileBytes(dbPath, payload);

        const auto res = runProcess(QStringLiteral(ZINCD_BINARY_PATH), {}, env);
        CHECK(res.exitCode == kExitStartupError);
        CHECK(readAllFileBytes(dbPath) == payload);
    }

    SECTION("corrupt non-SQLite .zinc/zinc.db with valid workspace.json") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        const auto env = defaultDaemonEnv(dir);
        const QString defaultWs = dir.filePath(QStringLiteral("xdg-data/zincd/workspace"));
        {
            REQUIRE(QDir().mkpath(defaultWs));
            QString wsErr;
            auto wsDir = zinc::ui::WorkspaceDirectory::open(
                defaultWs, wsErr, false, zinc::ui::WorkspaceDirectory::OpenMode::CreateOrOpen);
            REQUIRE(wsDir != nullptr);
        }
        const QString dbPath = QDir(defaultWs).filePath(QStringLiteral(".zinc/zinc.db"));
        const QByteArray payload("corrupt-non-sqlite-bytes");
        writeAllFileBytes(dbPath, payload);

        const auto res = runProcess(QStringLiteral(ZINCD_BINARY_PATH), {}, env);
        CHECK(res.exitCode == kExitStartupError);
        CHECK(readAllFileBytes(dbPath) == payload);
    }

    SECTION("non-empty directory with unrelated file") {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        const auto env = defaultDaemonEnv(dir);
        const QString unrelated = dir.filePath(QStringLiteral("xdg-data/zincd/workspace/keep.txt"));
        const QByteArray payload("keep me safe");
        writeAllFileBytes(unrelated, payload);

        const auto res = runProcess(QStringLiteral(ZINCD_BINARY_PATH), {}, env);
        CHECK(res.exitCode == kExitStartupError);
        CHECK(readAllFileBytes(unrelated) == payload);
    }
}
