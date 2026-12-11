#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <memory>

#include "application/Endpoint.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/ApiServer.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/OwnershipClaim.hpp"
#include "ui/qml_types.hpp"

#if defined(ZINC_APP_BINARY_PATH) && defined(ZINC_MCP_BINARY_PATH)

namespace {

namespace ep = zinc::application::endpoint;

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 10000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTest::qWait(5);
    }
    return predicate();
}

void registerTypesOnce() {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
}

class ScopedEnv {
public:
    void set(const char* name, const QString& value) {
        saved_.push_back({name, qEnvironmentVariableIsSet(name), qEnvironmentVariable(name)});
        qputenv(name, value.toUtf8());
    }
    void unset(const char* name) {
        saved_.push_back({name, qEnvironmentVariableIsSet(name), qEnvironmentVariable(name)});
        qunsetenv(name);
    }
    ~ScopedEnv() {
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
            if (it->had) qputenv(it->name, it->value.toUtf8());
            else qunsetenv(it->name);
        }
    }

private:
    struct Saved {
        const char* name;
        bool had;
        QString value;
    };
    std::vector<Saved> saved_;
};

// Pumps the Qt event loop while communicating with zinc-mcp so the in-process ApiServer stays responsive.
class GuiMcpClient {
public:
    void start(const QStringList& extraArgs, const QProcessEnvironment& env) {
        QStringList args{QStringLiteral("--zinc"), QStringLiteral(ZINC_APP_BINARY_PATH)};
        args.append(extraArgs);
        proc_.setProcessEnvironment(env);
        proc_.start(QStringLiteral(ZINC_MCP_BINARY_PATH), args);
        REQUIRE(waitUntil([&] { return proc_.state() == QProcess::Running; }, 5000));
    }

    void send(const QJsonObject& obj) {
        const QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + "\n";
        REQUIRE(proc_.write(line) == line.size());
    }

    QJsonObject readReply(int timeoutMs = 15000) {
        const bool ok = waitUntil([&] {
            buf_.append(proc_.readAllStandardOutput());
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
        REQUIRE(readReply().contains("result"));
        send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
    }

    void closeAndWait() {
        proc_.closeWriteChannel();
        REQUIRE(waitUntil([&] { return proc_.state() == QProcess::NotRunning; }, 10000));
        CHECK(proc_.exitCode() == 0);
    }

private:
    QProcess proc_;
    QByteArray buf_;
};

struct McpEditorHost {
    QTemporaryDir dir;
    ScopedEnv env;
    QString db;
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QObject* editor = nullptr;
    zinc::ui::DataStore* store = nullptr;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    std::unique_ptr<zinc::ui::OwnershipClaim> claim;
    std::unique_ptr<zinc::ui::ApiServer> server;
    ep::Paths paths;

    McpEditorHost() {
        REQUIRE(dir.isValid());
        db = dir.filePath("gui.db");
        env.set("ZINC_DB_PATH", db);
        env.set("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
        registerTypesOnce();
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import zinc\n"
            "Window {\n"
            "    width: 400; height: 300; visible: false\n"
            "    property alias ed: edA\n"
            "    function seedPage(markdown) {\n"
            "        DataStore.resetDatabase()\n"
            "        DataStore.applyPageUpdates([{ pageId: 'p1', title: 'Live MCP Page', parentId: '', depth: 0,\n"
            "            sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: markdown }])\n"
            "        return true\n"
            "    }\n"
            "    BlockEditor { id: edA; anchors.fill: parent }\n"
            "}\n",
            QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/McpGuiHost.qml")));
        if (component.status() == QQmlComponent::Error) {
            FAIL(component.errorString().toStdString());
        }
        root.reset(component.create());
        REQUIRE(root);
        editor = root->property("ed").value<QObject*>();
        qobject_cast<QQuickWindow*>(root.get())->show();
        store = zinc::ui::DataStore::sharedInstance(&engine);
        services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
        QString error;
        REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &error));
        paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
        claim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 1000);
        REQUIRE(claim);
        zinc::ui::ApiServerHooks hooks;
        hooks.context = [this] { return services->context(false); };
        hooks.workspaceToken = [this] { return store->workspaceStorageId().isEmpty() ? QStringLiteral("compatibility") : store->workspaceStorageId(); };
        server = std::make_unique<zinc::ui::ApiServer>(hooks);
        REQUIRE(server->listen(paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);
    }

    ~McpEditorHost() {
        server.reset();
    }

    void seed(const QString& md) { QMetaObject::invokeMethod(root.get(), "seedPage", Q_ARG(QVariant, md)); }
    QObject* model() const { return editor->property("blocksModel").value<QObject*>(); }
    int count() const { return model()->property("count").toInt(); }
    void load() { QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("p1"))); }
    void type(int row, const QString& text) {
        QMetaObject::invokeMethod(model(), "setProperty", Q_ARG(int, row), Q_ARG(QString, "content"), Q_ARG(QVariant, text));
        QMetaObject::invokeMethod(editor, "scheduleAutosave");
    }
    bool dirty() const { return editor->property("dirty").toBool(); }
    QString stored() const { return store->getPageContentMarkdown(QStringLiteral("p1")); }

    QProcessEnvironment childEnvironment() const {
        auto e = QProcessEnvironment::systemEnvironment();
        e.insert("QT_QPA_PLATFORM", "offscreen");
        e.insert("ZINC_DB_PATH", db);
        e.insert("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
        e.insert("ZINC_API_CLAIM_TIMEOUT_MS", "500");
        e.insert("XDG_CONFIG_HOME", dir.filePath("cfg"));
        e.insert("XDG_DATA_HOME", dir.filePath("data"));
        e.remove("DISPLAY");
        e.remove("WAYLAND_DISPLAY");
        return e;
    }
};

} // namespace

TEST_CASE("mcp gui: live GUI owner returns unsaved editor text via zinc-mcp", "[mcp][mcp-gui]") {
    McpEditorHost host;
    host.seed("saved-first-line\n\nsaved-second-line");
    host.load();
    REQUIRE(waitUntil([&] { return host.count() == 2; }));

    GuiMcpClient mcp;
    mcp.start({"--db", host.db}, host.childEnvironment());
    mcp.initialize();

    // 1. Saved search & get
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 2},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_search_pages"}, {"arguments", QJsonObject{{"query", "saved-first-line"}}}}},
    });
    const QJsonObject searchRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(searchRes.value("isError").toBool(false));
    REQUIRE(searchRes.value("structuredContent").toObject().value("results").toArray().size() >= 1);

    // 2. Make an unsaved edit in BlockEditor
    host.type(0, "unsaved-live-edit-xyz");
    REQUIRE(host.dirty());

    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 3},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_get_page"}, {"arguments", QJsonObject{{"pageId", "p1"}}}}},
    });
    const QJsonObject getRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(getRes.value("isError").toBool(false));
    const QString liveRev = getRes.value("structuredContent").toObject().value("page").toObject().value("revision").toString();
    CHECK(getRes.value("structuredContent").toObject().value("markdown").toString().contains("unsaved-live-edit-xyz"));
    CHECK(host.stored() == "saved-first-line\n\nsaved-second-line");

    // 3. Edit the open page via zinc_set_page_markdown through the live GUI owner
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 4},
        {"method", "tools/call"},
        {"params", QJsonObject{
            {"name", "zinc_set_page_markdown"},
            {"arguments", QJsonObject{
                {"pageId", "p1"},
                {"expectedRevision", liveRev},
                {"markdown", "# Updated via MCP\n\nlive-write-body-88\n"},
            }},
        }},
    });
    const QJsonObject setRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(setRes.value("isError").toBool(false));
    CHECK(setRes.value("structuredContent").toObject().value("durability").toString() == "accepted");

    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 5},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_get_page"}, {"arguments", QJsonObject{{"pageId", "p1"}}}}},
    });
    const QJsonObject getAfterRes = mcp.readReply().value("result").toObject();
    CHECK_FALSE(getAfterRes.value("isError").toBool(false));
    CHECK(getAfterRes.value("structuredContent").toObject().value("markdown").toString().contains("live-write-body-88"));

    mcp.closeAndWait();
}

TEST_CASE("mcp gui: workspace switch pins first workspace and blocks reads from new workspace", "[mcp][mcp-gui]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ws1Dir = dir.filePath("ws1");
    const QString ws2Dir = dir.filePath("ws2");
    REQUIRE(QDir().mkpath(ws1Dir));
    REQUIRE(QDir().mkpath(ws2Dir));

    struct ScopedZincProfileIdentity {
        bool prevTestMode = QStandardPaths::isTestModeEnabled();
        QString prevOrg = QCoreApplication::organizationName();
        QString prevApp = QCoreApplication::applicationName();
        ScopedZincProfileIdentity() {
            QStandardPaths::setTestModeEnabled(false);
            QCoreApplication::setOrganizationName(QStringLiteral("Zinc"));
            QCoreApplication::setApplicationName(QStringLiteral("Zinc"));
        }
        ~ScopedZincProfileIdentity() {
            QCoreApplication::setApplicationName(prevApp);
            QCoreApplication::setOrganizationName(prevOrg);
            QStandardPaths::setTestModeEnabled(prevTestMode);
        }
    };
    ScopedZincProfileIdentity profileGuard;

    ScopedEnv env;
    env.unset("ZINC_DB_PATH");
    env.set("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
    env.set("XDG_CONFIG_HOME", dir.filePath("cfg"));
    env.set("XDG_DATA_HOME", dir.filePath("data"));

    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(ws1Dir)));
    const QString ws1Token = store.workspaceStorageId();
    REQUIRE_FALSE(ws1Token.isEmpty());
    store.createPage(QStringLiteral("WS1 Secret Note"), QString(), QString(), 0, 0);

    zinc::ui::DataStoreServices services(store);
    QString dirErr;
    REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &dirErr));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
    auto claim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 1000);
    REQUIRE(claim);
    zinc::ui::ApiServerHooks hooks;
    hooks.context = [&] { return services.context(false); };
    hooks.workspaceToken = [&] { return store.workspaceStorageId(); };
    zinc::ui::ApiServer server(hooks);
    REQUIRE(server.listen(paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);

    auto childEnv = QProcessEnvironment::systemEnvironment();
    childEnv.insert("QT_QPA_PLATFORM", "offscreen");
    childEnv.insert("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
    childEnv.insert("XDG_CONFIG_HOME", dir.filePath("cfg"));
    childEnv.insert("XDG_DATA_HOME", dir.filePath("data"));
    childEnv.insert("ZINC_API_CLAIM_TIMEOUT_MS", "500");
    childEnv.remove("DISPLAY");
    childEnv.remove("WAYLAND_DISPLAY");
    childEnv.remove("ZINC_DB_PATH");

    GuiMcpClient mcp;
    mcp.start({}, childEnv);
    mcp.initialize();

    // First call pins ws1Token
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 10},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });
    const QJsonObject r1 = mcp.readReply().value("result").toObject();
    INFO(QJsonDocument(r1).toJson().toStdString());
    CHECK_FALSE(r1.value("isError").toBool(false));

    // Switch GUI owner to ws2
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(ws2Dir)));
    const QString ws2Token = store.workspaceStorageId();
    REQUIRE(ws2Token != ws1Token);
    store.createPage(QStringLiteral("WS2 Confidential Note"), QString(), QString(), 0, 0);

    // Subsequent call on same MCP session must fail with workspace-unavailable mismatch
    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 11},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_search_pages"}, {"arguments", QJsonObject{{"query", "Confidential"}}}}},
    });
    const QJsonObject r2 = mcp.readReply().value("result").toObject();
    CHECK(r2.value("isError").toBool() == true);
    CHECK(r2.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "workspace-unavailable");
    CHECK(r2.value("structuredContent").toObject().value("error").toObject().value("details").toObject().value("reason").toString() == "mismatch");

    mcp.closeAndWait();
}

TEST_CASE("mcp gui: unavailable owner returns tool error and idle bridge leaves storage available", "[mcp][mcp-gui]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString db = dir.filePath("locked.db");

    ScopedEnv env;
    env.set("ZINC_DB_PATH", db);
    env.set("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
    QString dirErr;
    REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &dirErr));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));

    // Hold OwnershipClaim without starting ApiServer -> simulates unresponsive owner
    auto claim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 1000);
    REQUIRE(claim);

    auto childEnv = QProcessEnvironment::systemEnvironment();
    childEnv.insert("QT_QPA_PLATFORM", "offscreen");
    childEnv.insert("ZINC_DB_PATH", db);
    childEnv.insert("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
    childEnv.insert("ZINC_API_CLAIM_TIMEOUT_MS", "200");
    childEnv.remove("DISPLAY");
    childEnv.remove("WAYLAND_DISPLAY");

    GuiMcpClient mcp;
    mcp.start({"--db", db}, childEnv);
    mcp.initialize();

    mcp.send({
        {"jsonrpc", "2.0"},
        {"id", 20},
        {"method", "tools/call"},
        {"params", QJsonObject{{"name", "zinc_list_notebooks"}, {"arguments", QJsonObject{}}}},
    });
    const QJsonObject lockedRes = mcp.readReply().value("result").toObject();
    CHECK(lockedRes.value("isError").toBool() == true);
    CHECK(lockedRes.value("structuredContent").toObject().value("error").toObject().value("code").toString() == "workspace-unavailable");
    CHECK(lockedRes.value("structuredContent").toObject().value("error").toObject().value("details").toObject().value("reason").toString() == "locked");

    // Release claim while zinc-mcp is idle; verify another claim can be acquired immediately
    claim.reset();
    auto secondClaim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 500);
    CHECK(secondClaim != nullptr);
    secondClaim.reset();

    mcp.closeAndWait();
}

#endif
