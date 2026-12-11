#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>

#include <chrono>

#if !defined(Q_OS_WIN)
#include <cerrno>
#include <csignal>
#endif

namespace {

template <typename Predicate>
bool waitUntil(Predicate&& pred, int timeoutMs = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        QTest::qWait(5);
    }
    return pred();
}

class McpClientProcess {
public:
    void start(const QStringList& extraArgs, const QProcessEnvironment& env) {
        QStringList args{QStringLiteral("--zinc"), QStringLiteral(ZINC_MCP_FAKE_ZINC_PATH)};
        args.append(extraArgs);
        proc_.setProcessEnvironment(env);
        proc_.start(QStringLiteral(ZINC_MCP_BINARY_PATH), args);
        REQUIRE(proc_.waitForStarted(5000));
    }

    void send(const QJsonObject& obj) {
        const QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + "\n";
        REQUIRE(proc_.write(line) == line.size());
        proc_.waitForBytesWritten(2000);
    }

    QJsonObject readReply(int timeoutMs = 5000) {
        const bool ok = waitUntil([&] {
            if (proc_.bytesAvailable() > 0) {
                buf_.append(proc_.readAllStandardOutput());
            } else {
                proc_.waitForReadyRead(5);
                buf_.append(proc_.readAllStandardOutput());
            }
            return buf_.contains('\n');
        }, timeoutMs);
        REQUIRE(ok);
        const int idx = buf_.indexOf('\n');
        const QByteArray line = buf_.left(idx);
        buf_.remove(0, idx + 1);
        return QJsonDocument::fromJson(line).object();
    }

    void initialize() {
        send({
            {"jsonrpc", "2.0"},
            {"id", 1},
            {"method", "initialize"},
            {"params", QJsonObject{{"protocolVersion", "2025-11-25"}}},
        });
        const QJsonObject initResp = readReply();
        REQUIRE(initResp.contains("result"));
        send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
    }

    void closeAndWait(int expectedExit = 0) {
        proc_.closeWriteChannel();
        REQUIRE(proc_.waitForFinished(5000));
        CHECK(proc_.exitCode() == expectedExit);
    }

    QProcess& process() { return proc_; }

private:
    QProcess proc_;
    QByteArray buf_;
};

} // namespace

TEST_CASE("mcp fake-backend: full tool round trips, structuredContent, and stderr isolation", "[mcp][fake-backend]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString traceFile = dir.filePath("trace.jsonl");

    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("ZINC_FAKE_MODE", "ok");
    env.insert("ZINC_FAKE_WORKSPACE", "ws-alpha");
    env.insert("ZINC_FAKE_STDERR", "NOISY_BACKEND_DIAGNOSTIC_SHOULD_NOT_APPEAR_ON_STDOUT");
    env.insert("ZINC_FAKE_TRACE_FILE", traceFile);

    McpClientProcess client;
    client.start({"--db", dir.filePath("compat.db")}, env);
    client.initialize();

    client.send({
        {"jsonrpc", "2.0"},
        {"id", 2},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_search_pages"}, {"arguments", QJsonObject{{"query", "alpha"}, {"limit", 10}}}}},
    });
    const QJsonObject searchResp = client.readReply();
    const QJsonObject searchRes = searchResp.value("result").toObject();
    CHECK_FALSE(searchRes.value("isError").toBool(false));
    CHECK(searchRes.value("structuredContent").toObject().value("total").toInt() == 1);
    CHECK(searchRes.value("content").toArray()[0].toObject().value("text").toString().contains("page-1"));

    client.send({
        {"jsonrpc", "2.0"},
        {"id", 3},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_get_page"}, {"arguments", QJsonObject{{"pageId", "page-1"}}}}},
    });
    const QJsonObject getResp = client.readReply();
    const QJsonObject getRes = getResp.value("result").toObject();
    CHECK(getRes.value("structuredContent").toObject().value("markdown").toString().contains("Hello from fake zinc"));
    CHECK(getRes.value("content").toArray()[0].toObject().value("text").toString().contains("Hello from fake zinc"));

    client.send({
        {"jsonrpc", "2.0"},
        {"id", 4},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });
    const QJsonObject listResp = client.readReply();
    const QJsonObject listRes = listResp.value("result").toObject();
    CHECK(listRes.value("structuredContent").toObject().value("notebooks").toArray().size() == 1);

    client.closeAndWait(0);

    // Verify trace: api.describe followed by pages.search with pinned workspace "ws-alpha" and --db passed
    QFile tf(traceFile);
    REQUIRE(tf.open(QIODevice::ReadOnly));
    const QList<QByteArray> lines = tf.readAll().split('\n');
    REQUIRE(lines.size() >= 4);
    const QJsonObject firstTrace = QJsonDocument::fromJson(lines[0]).object();
    CHECK(firstTrace.value("args").toArray().contains(QStringLiteral("--db")));
    CHECK(firstTrace.value("request").toObject().value("method").toString() == "api.describe");
    const QJsonObject secondTrace = QJsonDocument::fromJson(lines[1]).object();
    CHECK(secondTrace.value("request").toObject().value("method").toString() == "pages.search");
    CHECK(secondTrace.value("request").toObject().value("workspace").toString() == "ws-alpha");
}

TEST_CASE("mcp fake-backend: nonzero exit structured errors, bad JSON, and oversized stdout", "[mcp][fake-backend]") {
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("ZINC_FAKE_MODE", "nonzero-error");
    env.insert("ZINC_FAKE_ERROR_CODE", "not-found");
    env.insert("ZINC_FAKE_ERROR_MSG", "Page not found: missing");
    env.insert("ZINC_FAKE_EXIT_CODE", "1");

    {
        McpClientProcess client;
        client.start({}, env);
        client.initialize();
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 10},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject res = client.readReply().value("result").toObject();
        CHECK(res.value("isError").toBool() == true);
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "not-found");
        client.closeAndWait(0);
    }

    {
        auto badEnv = QProcessEnvironment::systemEnvironment();
        badEnv.insert("ZINC_FAKE_MODE", "bad-json");
        McpClientProcess client;
        client.start({}, badEnv);
        client.initialize();
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 11},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject res = client.readReply().value("result").toObject();
        CHECK(res.value("isError").toBool() == true);
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "backend-protocol-error");
        client.closeAndWait(0);
    }

    {
        auto overEnv = QProcessEnvironment::systemEnvironment();
        overEnv.insert("ZINC_FAKE_MODE", "oversized-stdout");
        McpClientProcess client;
        client.start({}, overEnv);
        client.initialize();
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 12},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject res = client.readReply().value("result").toObject();
        CHECK(res.value("isError").toBool() == true);
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "limit-exceeded");
        client.closeAndWait(0);
    }
}

TEST_CASE("mcp fake-backend: retry unavailable workspace then pin, and reject workspace switch", "[mcp][fake-backend]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    {
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("ZINC_FAKE_MODE", "retry-workspace");
        env.insert("ZINC_FAKE_STATE_FILE", dir.filePath("retry.state"));
        McpClientProcess client;
        client.start({}, env);
        client.initialize();

        // First call: workspace unavailable -> tool error, not pinned
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 20},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject errRes = client.readReply().value("result").toObject();
        CHECK(errRes.value("isError").toBool() == true);
        CHECK(errRes.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "workspace-unavailable");

        // Second call: workspace becomes available -> succeeds and pins
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 21},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject okRes = client.readReply().value("result").toObject();
        CHECK_FALSE(okRes.value("isError").toBool(false));
        client.closeAndWait(0);
    }

    {
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("ZINC_FAKE_MODE", "switch-workspace");
        env.insert("ZINC_FAKE_STATE_FILE", dir.filePath("switch.state"));
        McpClientProcess client;
        client.start({}, env);
        client.initialize();

        // Call 1 (describe + list) pins ws-1
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 30},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        CHECK_FALSE(client.readReply().value("result").toObject().value("isError").toBool(false));

        // Call 2: backend switched to ws-2 -> workspace-unavailable mismatch
        client.send({
            {"jsonrpc", "2.0"},
            {"id", 31},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject mismatchRes = client.readReply().value("result").toObject();
        CHECK(mismatchRes.value("isError").toBool() == true);
        CHECK(mismatchRes.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "workspace-unavailable");
        CHECK(mismatchRes.value("structuredContent").toObject().value("error").toObject().value("details").toObject().value("reason").toString() == "mismatch");
        client.closeAndWait(0);
    }
}

TEST_CASE("mcp fake-backend: backend timeout kills hung process group and keeps session alive", "[mcp][fake-backend]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString childPidFile = dir.filePath("child.pid");

    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("ZINC_FAKE_MODE", "hang");
    env.insert("ZINC_FAKE_CHILD_PID_FILE", childPidFile);
    env.insert("ZINC_MCP_BACKEND_TIMEOUT_MS", "200");
    env.insert("ZINC_MCP_SHUTDOWN_GRACE_MS", "80");

    McpClientProcess client;
    client.start({}, env);
    client.initialize();

    client.send({
        {"jsonrpc", "2.0"},
        {"id", 40},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });
    const QJsonObject res = client.readReply(5000).value("result").toObject();
    CHECK(res.value("isError").toBool() == true);
    CHECK(res.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "backend-timeout");

    // Session still answers ping after timeout
    client.send({{"jsonrpc", "2.0"}, {"id", 41}, {"method", "ping"}});
    CHECK(client.readReply().contains("result"));

    client.closeAndWait(0);

#if !defined(Q_OS_WIN)
    QFile pf(childPidFile);
    if (pf.open(QIODevice::ReadOnly)) {
        const pid_t childPid = static_cast<pid_t>(pf.readAll().trimmed().toLongLong());
        if (childPid > 0) {
            CHECK(waitUntil([&] { return ::kill(childPid, 0) != 0 && errno == ESRCH; }, 2000));
        }
    }
#endif
}

TEST_CASE("mcp fake-backend: shutdown on stdin EOF during hung backend call kills child group cleanly", "[mcp][fake-backend]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString childPidFile = dir.filePath("eof_child.pid");

    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("ZINC_FAKE_MODE", "hang");
    env.insert("ZINC_FAKE_CHILD_PID_FILE", childPidFile);
    env.insert("ZINC_MCP_BACKEND_TIMEOUT_MS", "30000");
    env.insert("ZINC_MCP_SHUTDOWN_GRACE_MS", "100");

    McpClientProcess client;
    client.start({}, env);
    client.initialize();

    client.send({
        {"jsonrpc", "2.0"},
        {"id", 50},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });

    // Wait until the hung child spawned its grandchild sleep process
    REQUIRE(waitUntil([&] { return QFile::exists(childPidFile); }, 3000));

    client.process().closeWriteChannel();
    REQUIRE(client.process().waitForFinished(3000));
    CHECK(client.process().exitCode() == 0);

#if !defined(Q_OS_WIN)
    QFile pf(childPidFile);
    REQUIRE(pf.open(QIODevice::ReadOnly));
    const pid_t childPid = static_cast<pid_t>(pf.readAll().trimmed().toLongLong());
    REQUIRE(childPid > 0);
    CHECK(waitUntil([&] { return ::kill(childPid, 0) != 0 && errno == ESRCH; }, 2000));
#endif
}

#if !defined(Q_OS_WIN)
TEST_CASE("mcp fake-backend: shutdown on SIGTERM during hung backend call cleans up and exits", "[mcp][fake-backend]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString childPidFile = dir.filePath("sig_child.pid");

    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("ZINC_FAKE_MODE", "hang");
    env.insert("ZINC_FAKE_CHILD_PID_FILE", childPidFile);
    env.insert("ZINC_MCP_BACKEND_TIMEOUT_MS", "30000");
    env.insert("ZINC_MCP_SHUTDOWN_GRACE_MS", "100");

    McpClientProcess client;
    client.start({}, env);
    client.initialize();

    client.send({
        {"jsonrpc", "2.0"},
        {"id", 60},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });

    REQUIRE(waitUntil([&] { return QFile::exists(childPidFile); }, 3000));
    ::kill(static_cast<pid_t>(client.process().processId()), SIGTERM);
    REQUIRE(client.process().waitForFinished(3000));

    QFile pf(childPidFile);
    REQUIRE(pf.open(QIODevice::ReadOnly));
    const pid_t childPid = static_cast<pid_t>(pf.readAll().trimmed().toLongLong());
    REQUIRE(childPid > 0);
    CHECK(waitUntil([&] { return ::kill(childPid, 0) != 0 && errno == ESRCH; }, 2000));
}
#endif
