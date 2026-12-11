#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>

#include <chrono>

namespace {

template <typename Predicate>
bool waitUntil(Predicate&& pred, int timeoutMs = 10000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        QTest::qWait(5);
    }
    return pred();
}

QProcessEnvironment isolatedEnv(const QTemporaryDir& dir) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("QT_QPA_PLATFORM", "offscreen");
    env.insert("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
    env.insert("XDG_CONFIG_HOME", dir.filePath("cfg"));
    env.insert("XDG_DATA_HOME", dir.filePath("data"));
    env.insert("XDG_CACHE_HOME", dir.filePath("cache"));
    env.remove("DISPLAY");
    env.remove("WAYLAND_DISPLAY");
    env.remove("ZINC_WORKSPACE_PATH");
    env.remove("ZINC_DB_PATH");
    env.remove("ZINC_ATTACHMENTS_DIR");
    return env;
}

QJsonObject callZincApi(const QProcessEnvironment& env, const QStringList& extraArgs, const QJsonObject& req) {
    QProcess proc;
    proc.setProcessEnvironment(env);
    QStringList args{QStringLiteral("api")};
    args.append(extraArgs);
    proc.start(QStringLiteral(ZINC_APP_BINARY_PATH), args);
    REQUIRE(proc.waitForStarted(10000));
    proc.write(QJsonDocument(req).toJson(QJsonDocument::Compact) + "\n");
    proc.closeWriteChannel();
    REQUIRE(proc.waitForFinished(15000));
    const QJsonObject resp = QJsonDocument::fromJson(proc.readAllStandardOutput()).object();
    REQUIRE(resp.value("ok").toBool());
    return resp;
}

class RealMcpSession {
public:
    void start(const QStringList& extraArgs, const QProcessEnvironment& env) {
        QStringList args{QStringLiteral("--zinc"), QStringLiteral(ZINC_APP_BINARY_PATH)};
        args.append(extraArgs);
        proc_.setProcessEnvironment(env);
        proc_.start(QStringLiteral(ZINC_MCP_BINARY_PATH), args);
        REQUIRE(proc_.waitForStarted(10000));
    }

    void send(const QJsonObject& obj) {
        const QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + "\n";
        REQUIRE(proc_.write(line) == line.size());
        proc_.waitForBytesWritten(2000);
    }

    QJsonObject readReply(int timeoutMs = 15000) {
        const bool ok = waitUntil([&] {
            if (proc_.bytesAvailable() > 0) {
                buf_.append(proc_.readAllStandardOutput());
            } else {
                proc_.waitForReadyRead(10);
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

    void closeAndWait() {
        proc_.closeWriteChannel();
        REQUIRE(proc_.waitForFinished(10000));
        CHECK(proc_.exitCode() == 0);
    }

private:
    QProcess proc_;
    QByteArray buf_;
};

} // namespace

TEST_CASE("mcp integration: real zinc headless search, get, list, and idle lock freedom", "[mcp][integration]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString dbPath = dir.filePath("notes.db");
    const auto env = isolatedEnv(dir);

    // Seed notebook and page via real `zinc api --db <dbPath>`
    const auto nbResp = callZincApi(env, {"--db", dbPath}, {
        {"apiVersion", 1},
        {"id", "seed-nb"},
        {"method", "notebooks.create"},
        {"params", QJsonObject{{"name", "MCP Test Notebook"}}},
    });
    const QString notebookId = nbResp.value("result").toObject().value("notebookId").toString();
    REQUIRE_FALSE(notebookId.isEmpty());

    const auto pgResp = callZincApi(env, {"--db", dbPath}, {
        {"apiVersion", 1},
        {"id", "seed-pg"},
        {"method", "pages.create"},
        {"params", QJsonObject{{"title", "MCP Target Note"}, {"notebookId", notebookId}}},
    });
    const QString pageId = pgResp.value("result").toObject().value("pageId").toString();
    REQUIRE_FALSE(pageId.isEmpty());

    const auto getInit = callZincApi(env, {"--db", dbPath}, {
        {"apiVersion", 1},
        {"id", "seed-get"},
        {"method", "pages.get"},
        {"params", QJsonObject{{"pageId", pageId}}},
    });
    const QString rev = getInit.value("result").toObject().value("page").toObject().value("revision").toString();

    callZincApi(env, {"--db", dbPath}, {
        {"apiVersion", 1},
        {"id", "seed-md"},
        {"method", "pages.setMarkdown"},
        {"params", QJsonObject{
            {"pageId", pageId},
            {"expectedRevision", rev},
            {"markdown", "# MCP Target Note\n\nSecret token: cobalt-lantern-42\n"},
        }},
    });

    // Launch real zinc-mcp against real zinc
    RealMcpSession mcp;
    mcp.start({"--db", dbPath}, env);
    mcp.initialize();

    mcp.send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
    const QJsonArray tools = mcp.readReply().value("result").toObject().value("tools").toArray();
    REQUIRE(tools.size() == 10);

    // 1. zinc_list_notebooks
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 3},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });
    const QJsonObject nbToolRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(nbToolRes.value("isError").toBool(false));
    bool foundNotebook = false;
    for (const auto& val : nbToolRes.value("structuredContent").toObject().value("notebooks").toArray()) {
        if (val.toObject().value("notebookId").toString() == notebookId) {
            foundNotebook = true;
            CHECK(val.toObject().value("name").toString() == "MCP Test Notebook");
            CHECK(val.toObject().value("pageCount").toInt() >= 1);
        }
    }
    CHECK(foundNotebook);

    // 2. zinc_search_pages
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 4},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_search_pages"}, {"arguments", QJsonObject{{"query", "cobalt-lantern-42"}}}}},
    });
    const QJsonObject searchRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(searchRes.value("isError").toBool(false));
    const QJsonArray hits = searchRes.value("structuredContent").toObject().value("results").toArray();
    REQUIRE(hits.size() >= 1);
    CHECK(hits[0].toObject().value("pageId").toString() == pageId);

    // 3. zinc_get_page
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 5},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_get_page"}, {"arguments", QJsonObject{{"pageId", pageId}}}}},
    });
    const QJsonObject getRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(getRes.value("isError").toBool(false));
    CHECK(getRes.value("structuredContent").toObject().value("markdown").toString().contains("cobalt-lantern-42"));

    // 4. Nonexistent page -> not-found tool error
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 6},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_get_page"}, {"arguments", QJsonObject{{"pageId", "nonexistent-page-id"}}}}},
    });
    const QJsonObject missingRes = mcp.readReply().value("result").toObject();
    CHECK(missingRes.value("isError").toBool() == true);
    CHECK(missingRes.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "not-found");

    // 5. While zinc-mcp is idle, another zinc api write succeeds (no lock held)
    const auto siblingResp = callZincApi(env, {"--db", dbPath}, {
        {"apiVersion", 1},
        {"id", "sibling"},
        {"method", "pages.create"},
        {"params", QJsonObject{{"title", "Concurrent Sibling"}, {"loose", true}}},
    });
    CHECK(siblingResp.value("ok").toBool());

    mcp.closeAndWait();
}

TEST_CASE("mcp integration: explicit --workspace mismatch and missing workspace return tool error", "[mcp][integration]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = isolatedEnv(dir);

    // Wrong workspace token on --db storage (whose token is "compatibility")
    {
        RealMcpSession mcp;
        mcp.start({"--db", dir.filePath("compat.db"), "--workspace", "wrong-token"}, env);
        mcp.initialize();
        mcp.send({
            {"jsonrpc", "2.0"},
            {"id", 10},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject res = mcp.readReply().value("result").toObject();
        CHECK(res.value("isError").toBool() == true);
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "workspace-unavailable");
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("details").toObject().value("reason").toString() == "mismatch");
        mcp.closeAndWait();
    }

    // Empty profile with no workspace open: handshake succeeds, tool call fails cleanly
    {
        QTemporaryDir emptyDir;
        REQUIRE(emptyDir.isValid());
        auto emptyEnv = isolatedEnv(emptyDir);
        emptyEnv.insert("ZINC_WORKSPACE_PATH", emptyDir.filePath("missing-workspace"));
        RealMcpSession mcp;
        mcp.start({}, emptyEnv);
        mcp.initialize();
        mcp.send({{"jsonrpc", "2.0"}, {"id", 20}, {"method", "tools/list"}});
        CHECK(mcp.readReply().value("result").toObject().value("tools").toArray().size() == 10);

        mcp.send({
            {"jsonrpc", "2.0"},
            {"id", 21},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        });
        const QJsonObject res = mcp.readReply().value("result").toObject();
        CHECK(res.value("isError").toBool() == true);
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "workspace-unavailable");
        CHECK(res.value("structuredContent").toObject().value("error").toObject().value("details").toObject().value("reason").toString() == "none-open");
        mcp.closeAndWait();
    }
}

TEST_CASE("mcp integration: real zinc write tools create, edit, rename, move, and list pages/notebooks", "[mcp][integration]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString dbPath = dir.filePath("write-test.db");
    const auto env = isolatedEnv(dir);

    RealMcpSession mcp;
    mcp.start({"--db", dbPath}, env);
    mcp.initialize();

    auto callTool = [&](int id, const QString& name, const QJsonObject& args) -> QJsonObject {
        mcp.send({
            {"jsonrpc", "2.0"},
            {"id", id},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", name}, {"arguments", args}}},
        });
        return mcp.readReply().value("result").toObject();
    };

    // 1. Create and rename notebook
    const QJsonObject nbCreate = callTool(10, "zinc_create_notebook", {{"name", "Agentic"}});
    CHECK_FALSE(nbCreate.value("isError").toBool(false));
    const QString notebookId = nbCreate.value("structuredContent").toObject().value("notebookId").toString();
    REQUIRE_FALSE(notebookId.isEmpty());

    const QJsonObject nbRename = callTool(11, "zinc_rename_notebook", {{"notebookId", notebookId}, {"name", "Agentic Renamed"}});
    CHECK_FALSE(nbRename.value("isError").toBool(false));
    CHECK(nbRename.value("structuredContent").toObject().value("name").toString() == "Agentic Renamed");

    // 2. Create parent page in notebook and child subpage under it
    const QJsonObject parentCreate = callTool(12, "zinc_create_page", {{"title", "Parent Page"}, {"notebookId", notebookId}});
    CHECK_FALSE(parentCreate.value("isError").toBool(false));
    const QString parentId = parentCreate.value("structuredContent").toObject().value("pageId").toString();
    REQUIRE_FALSE(parentId.isEmpty());

    const QJsonObject childCreate = callTool(13, "zinc_create_page", {{"title", "Child Page"}, {"parentPageId", parentId}});
    CHECK_FALSE(childCreate.value("isError").toBool(false));
    const QString childId = childCreate.value("structuredContent").toObject().value("pageId").toString();
    REQUIRE_FALSE(childId.isEmpty());

    // 3. Read initial revision, update markdown, verify stale revision rejection
    const QJsonObject getInit = callTool(14, "zinc_get_page", {{"pageId", childId}});
    CHECK_FALSE(getInit.value("isError").toBool(false));
    const QString rev1 = getInit.value("structuredContent").toObject().value("page").toObject().value("revision").toString();
    REQUIRE_FALSE(rev1.isEmpty());

    const QJsonObject setMd = callTool(15, "zinc_set_page_markdown", {
        {"pageId", childId},
        {"expectedRevision", rev1},
        {"markdown", "# Child\n\nwritten-via-mcp-77\n"},
    });
    CHECK_FALSE(setMd.value("isError").toBool(false));
    const QString rev2 = setMd.value("structuredContent").toObject().value("revision").toString();
    CHECK(rev2 != rev1);

    const QJsonObject staleMd = callTool(16, "zinc_set_page_markdown", {
        {"pageId", childId},
        {"expectedRevision", rev1},
        {"markdown", "# Stale\n"},
    });
    CHECK(staleMd.value("isError").toBool() == true);
    CHECK(staleMd.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "stale-target");

    // 4. Rename child page and list children under parentId
    const QJsonObject renamePg = callTool(17, "zinc_rename_page", {{"pageId", childId}, {"title", "Child Page Renamed"}});
    CHECK_FALSE(renamePg.value("isError").toBool(false));

    const QJsonObject listChildren = callTool(18, "zinc_list_pages", {{"parentPageId", parentId}});
    CHECK_FALSE(listChildren.value("isError").toBool(false));
    const QJsonArray childPages = listChildren.value("structuredContent").toObject().value("pages").toArray();
    REQUIRE(childPages.size() == 1);
    CHECK(childPages[0].toObject().value("pageId").toString() == childId);
    CHECK(childPages[0].toObject().value("title").toString() == "Child Page Renamed");

    // 5. Move child page to loose notes
    const QJsonObject movePg = callTool(19, "zinc_move_page", {{"pageId", childId}, {"loose", true}});
    CHECK_FALSE(movePg.value("isError").toBool(false));
    CHECK(movePg.value("structuredContent").toObject().value("notebookId").isNull());
    CHECK(movePg.value("structuredContent").toObject().value("parentId").isNull());

    // 6. Search finds the written content
    const QJsonObject searchPg = callTool(20, "zinc_search_pages", {{"query", "written-via-mcp-77"}});
    CHECK_FALSE(searchPg.value("isError").toBool(false));
    const QJsonArray hits = searchPg.value("structuredContent").toObject().value("results").toArray();
    REQUIRE(hits.size() >= 1);
    CHECK(hits[0].toObject().value("pageId").toString() == childId);

    mcp.closeAndWait();
}

TEST_CASE("mcp integration: --read-only lists 4 read tools and rejects write tools", "[mcp][integration]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString dbPath = dir.filePath("ro-test.db");
    const auto env = isolatedEnv(dir);

    RealMcpSession mcp;
    mcp.start({"--db", dbPath, "--read-only"}, env);
    mcp.initialize();

    mcp.send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
    const QJsonArray tools = mcp.readReply().value("result").toObject().value("tools").toArray();
    REQUIRE(tools.size() == 4);

    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 3},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_create_page"}, {"arguments", QJsonObject{{"title", "Blocked"}}}}},
    });
    const QJsonObject resp = mcp.readReply();
    CHECK(resp.value("error").toObject().value("code").toInt() == -32602);

    mcp.closeAndWait();
}
