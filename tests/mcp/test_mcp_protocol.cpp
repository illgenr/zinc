#include <catch2/catch_test_macros.hpp>

#include "mcp/McpProtocol.hpp"
#include "mcp/McpServer.hpp"
#include "mcp/ToolCatalog.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <vector>

using namespace zinc::mcp;

namespace {

class MockBackend final : public BackendAdapter {
public:
    struct Call {
        BackendRequest req;
        std::function<void(BackendResponse)> onDone;
    };

    bool autoRespond = true;
    std::vector<Call> calls;
    std::vector<BackendRequest> history;
    bool cancelled = false;
    qint64 maxResponseBytes = 0;

    void invoke(const BackendRequest& request, std::function<void(BackendResponse)> onDone) override {
        history.push_back(request);
        if (autoRespond) {
            BackendResponse resp;
            resp.ok = true;
            resp.workspace = QStringLiteral("ws-mock");
            if (request.method == QLatin1String("api.describe")) {
                resp.result = QJsonObject{
                    {QStringLiteral("workspace"), QStringLiteral("ws-mock")},
                    {QStringLiteral("limits"), QJsonObject{{QStringLiteral("maxFrameBytes"), 8388608}}},
                    {QStringLiteral("operations"),
                     QJsonArray{
                         QJsonObject{{QStringLiteral("name"), QStringLiteral("pages.search")}, {QStringLiteral("available"), true}},
                         QJsonObject{{QStringLiteral("name"), QStringLiteral("pages.get")}, {QStringLiteral("available"), true}},
                         QJsonObject{{QStringLiteral("name"), QStringLiteral("notebooks.list")}, {QStringLiteral("available"), true}},
                     }},
                };
            } else if (request.method == QLatin1String("notebooks.list")) {
                resp.result = QJsonObject{
                    {QStringLiteral("notebooks"), QJsonArray{}},
                    {QStringLiteral("total"), 0},
                    {QStringLiteral("limit"), 50},
                    {QStringLiteral("offset"), 0},
                    {QStringLiteral("hasMore"), false},
                };
            }
            onDone(resp);
            return;
        }
        calls.push_back(Call{request, std::move(onDone)});
    }

    void cancelActive(std::function<void()> onCleanedUp) override {
        cancelled = true;
        calls.clear();
        if (onCleanedUp) {
            onCleanedUp();
        }
    }

    bool isBusy() const override { return !calls.empty(); }
    void setMaxResponseBytes(qint64 maxBytes) override { maxResponseBytes = maxBytes; }
};

QByteArray jsonLine(const QJsonObject& obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QJsonObject parseLine(const QByteArray& raw) {
    REQUIRE(raw.endsWith('\n'));
    const QByteArray trimmed = raw.left(raw.size() - 1);
    CHECK_FALSE(trimmed.contains('\n'));
    return QJsonDocument::fromJson(trimmed).object();
}

} // namespace

TEST_CASE("mcp protocol: JSON-RPC parsing rejects malformed, non-object, batch, and oversized messages", "[mcp][protocol]") {
    CHECK(parseJsonRpcLine("not json").errorCode == kParseError);
    CHECK(parseJsonRpcLine("[1,2]").errorCode == kInvalidRequest);
    CHECK(parseJsonRpcLine("{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"ping\"}").errorCode == kInvalidRequest);
    CHECK(parseJsonRpcLine("{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"ping\"}").errorCode == kInvalidRequest);
    CHECK(parseJsonRpcLine("{\"jsonrpc\":\"2.0\",\"id\":1.5,\"method\":\"ping\"}").errorCode == kInvalidRequest);
    CHECK(parseJsonRpcLine("{\"jsonrpc\":\"2.0\",\"id\":true,\"method\":\"ping\"}").errorCode == kInvalidRequest);
    CHECK(parseJsonRpcLine("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"params\":[]}").errorCode == kInvalidParams);

    const QByteArray oversized(kMaxInboundMessageBytes + 1, 'a');
    CHECK(parseJsonRpcLine(oversized).errorCode == kInvalidRequest);
}

TEST_CASE("mcp protocol: initialization, version negotiation, ping, and tools/list", "[mcp][protocol]") {
    MockBackend backend;
    std::vector<QByteArray> out;
    McpServer server(backend, {std::nullopt, QStringLiteral("2.5.1"), 4}, [&](const QByteArray& bytes) {
        out.push_back(bytes);
        return true;
    });

    // ping allowed before initialize
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "ping"}}));
    REQUIRE(out.size() == 1);
    CHECK(parseLine(out.back()).value("result").toObject().isEmpty());

    // tools/list before initialize rejected
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}}));
    REQUIRE(out.size() == 2);
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidRequest);

    // initialize with older version negotiates to 2025-11-25
    server.handleLine(jsonLine({
        {"jsonrpc", "2.0"},
        {"id", 3},
        {"method", "initialize"},
        {"params", QJsonObject{{"protocolVersion", "2024-11-05"}, {"capabilities", QJsonObject{}}, {"clientInfo", QJsonObject{{"name", "test"}}}}},
    }));
    REQUIRE(out.size() == 3);
    const QJsonObject initResp = parseLine(out.back());
    CHECK(initResp.value("result").toObject().value("protocolVersion").toString() == QString::fromLatin1(kProtocolVersion));
    CHECK(initResp.value("result").toObject().value("capabilities").toObject().contains("tools"));
    CHECK(initResp.value("result").toObject().value("serverInfo").toObject().value("name").toString() == "zinc-mcp");

    // duplicate initialize rejected
    server.handleLine(jsonLine({
        {"jsonrpc", "2.0"},
        {"id", 4},
        {"method", "initialize"},
        {"params", QJsonObject{{"protocolVersion", "2025-11-25"}}},
    }));
    REQUIRE(out.size() == 4);
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidRequest);

    // initialized notification emits nothing
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
    CHECK(out.size() == 4);

    // tools/list succeeds without contacting backend
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", "t1"}, {"method", "tools/list"}}));
    REQUIRE(out.size() == 5);
    CHECK(backend.history.empty());
    const QJsonArray tools = parseLine(out.back()).value("result").toObject().value("tools").toArray();
    REQUIRE(tools.size() == 10);
    CHECK(tools[0].toObject().value("name").toString() == "zinc_search_pages");
    CHECK(tools[1].toObject().value("name").toString() == "zinc_get_page");
    CHECK(tools[2].toObject().value("name").toString() == "zinc_list_notebooks");
    CHECK(tools[3].toObject().value("name").toString() == "zinc_list_pages");
    CHECK(tools[4].toObject().value("name").toString() == "zinc_create_page");
    CHECK(tools[5].toObject().value("name").toString() == "zinc_set_page_markdown");
    CHECK(tools[6].toObject().value("name").toString() == "zinc_rename_page");
    CHECK(tools[7].toObject().value("name").toString() == "zinc_move_page");
    CHECK(tools[8].toObject().value("name").toString() == "zinc_create_notebook");
    CHECK(tools[9].toObject().value("name").toString() == "zinc_rename_notebook");
    for (int i = 0; i < tools.size(); ++i) {
        const auto t = tools[i].toObject();
        CHECK(t.value("inputSchema").toObject().value("additionalProperties").toBool(true) == false);
        CHECK(t.value("annotations").toObject().value("destructiveHint").toBool(true) == false);
        CHECK(t.value("annotations").toObject().value("readOnlyHint").toBool(i >= 4) == (i < 4));
    }

    // unknown method -> -32601
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 5}, {"method", "resources/list"}}));
    REQUIRE(out.size() == 6);
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kMethodNotFound);

    // oversized line -> -32600 with id null
    server.handleOversizedLine();
    REQUIRE(out.size() == 7);
    const QJsonObject overObj = parseLine(out.back());
    CHECK(overObj.value("id").isNull());
    CHECK(overObj.value("error").toObject().value("code").toInt() == kInvalidRequest);
}

TEST_CASE("mcp protocol: tool argument validation rejects invalid args before backend call", "[mcp][protocol]") {
    MockBackend backend;
    std::vector<QByteArray> out;
    McpServer server(backend, {std::nullopt, QStringLiteral("2.5.1"), 4}, [&](const QByteArray& bytes) {
        out.push_back(bytes);
        return true;
    });
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}}}}));
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
    out.clear();

    const auto callTool = [&](const QString& name, const QJsonObject& args) {
        server.handleLine(jsonLine({
            {"jsonrpc", "2.0"},
            {"id", 10},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", name}, {"arguments", args}}},
        }));
    };

    callTool("pages.delete", {{"pageId", "p1"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_search_pages", {{"query", "   "}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_search_pages", {{"query", QString(513, 'a')}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_search_pages", {{"query", "ok"}, {"limit", 201}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_search_pages", {{"query", "ok"}, {"limit", 1.5}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_search_pages", {{"query", "ok"}, {"extra", true}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_get_page", {});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_list_notebooks", {{"offset", -1}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_list_pages", {{"loose", true}, {"notebookId", "nb-1"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_list_pages", {{"loose", "true"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_create_page", {{"title", "A"}, {"parentPageId", "p1"}, {"notebookId", "nb-1"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_create_page", {{"title", "   "}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_set_page_markdown", {{"pageId", "p1"}, {"markdown", "hi"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_set_page_markdown", {{"pageId", "p1"}, {"expectedRevision", "r1"}, {"markdown", "hi"}, {"flush", "yes"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_move_page", {{"pageId", "p1"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_move_page", {{"pageId", "p1"}, {"notebookId", "nb-1"}, {"loose", true}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    callTool("zinc_delete_page", {{"pageId", "p1"}});
    CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);

    CHECK(backend.history.empty());

    // Empty markdown ("") is valid for zinc_set_page_markdown
    const auto emptyMd = validateAndMapToolCall(
        QStringLiteral("zinc_set_page_markdown"),
        QJsonObject{{"pageId", "p1"}, {"expectedRevision", "r1"}, {"markdown", ""}});
    CHECK(emptyMd.call.has_value());
}

TEST_CASE("mcp protocol: readOnly mode lists only read tools and rejects write tools before backend", "[mcp][protocol]") {
    MockBackend backend;
    std::vector<QByteArray> out;
    McpServer server(backend, {std::nullopt, QStringLiteral("2.5.1"), 4, true}, [&](const QByteArray& bytes) {
        out.push_back(bytes);
        return true;
    });
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}}}}));
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
    out.clear();

    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}}));
    REQUIRE(out.size() == 1);
    const QJsonArray tools = parseLine(out.back()).value("result").toObject().value("tools").toArray();
    REQUIRE(tools.size() == 4);
    CHECK(tools[0].toObject().value("name").toString() == "zinc_search_pages");
    CHECK(tools[1].toObject().value("name").toString() == "zinc_get_page");
    CHECK(tools[2].toObject().value("name").toString() == "zinc_list_notebooks");
    CHECK(tools[3].toObject().value("name").toString() == "zinc_list_pages");

    for (const char* writeName : {"zinc_create_page", "zinc_set_page_markdown", "zinc_rename_page",
                                  "zinc_move_page", "zinc_create_notebook", "zinc_rename_notebook"}) {
        server.handleLine(jsonLine({
            {"jsonrpc", "2.0"},
            {"id", 3},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", QString::fromLatin1(writeName)}, {"arguments", QJsonObject{}}}},
        }));
        CHECK(parseLine(out.back()).value("error").toObject().value("code").toInt() == kInvalidParams);
    }
    CHECK(backend.history.empty());
}

TEST_CASE("mcp protocol: bounded pending queue returns server overloaded when full", "[mcp][protocol]") {
    MockBackend backend;
    backend.autoRespond = false;
    std::vector<QByteArray> out;
    McpServer server(backend, {std::nullopt, QStringLiteral("2.5.1"), 2}, [&](const QByteArray& bytes) {
        out.push_back(bytes);
        return true;
    });
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}}}}));
    server.handleLine(jsonLine({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
    out.clear();

    const auto sendList = [&](int id) {
        server.handleLine(jsonLine({
            {"jsonrpc", "2.0"},
            {"id", id},
            {"method", "tools/call"},
            {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
        }));
    };

    // 1 active + 2 queued = ok; 4th -> -32000
    sendList(10);
    sendList(11);
    sendList(12);
    sendList(13);

    REQUIRE(out.size() == 1);
    const QJsonObject err = parseLine(out.back());
    CHECK(err.value("id").toInt() == 13);
    CHECK(err.value("error").toObject().value("code").toInt() == kServerOverloaded);
}
