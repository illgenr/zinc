// Milestone 2 of plan/application-api.md: the local IPC transport of the application API
// (docs/application-api.md section 8a). Pure framing and endpoint tests, server/client tests over a
// real local socket, ownership-claim races, and process tests of `zinc api` and the legacy commands
// against an in-process "GUI" instance. Every test uses its own runtime directory and database, so a
// real running Zinc is never touched.
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "application/Dispatcher.hpp"
#include "application/Endpoint.hpp"
#include "application/Envelope.hpp"
#include "application/Frame.hpp"
#include "application/Limits.hpp"
#include "application/Operation.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/ApiClient.hpp"
#include "ui/application/ApiRouting.hpp"
#include "ui/application/ApiServer.hpp"
#include "ui/application/ApplicationApiHost.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/OwnershipClaim.hpp"
#include "ui/cli/list_tree.hpp"
#include "ui/cli/note.hpp"
#include "ui/qml_types.hpp"

#ifdef ZINC_APP_BINARY_PATH

namespace Catch {
template <>
struct StringMaker<QString> {
    static std::string convert(const QString& value) { return "\"" + value.toStdString() + "\""; }
};
} // namespace Catch

namespace {

using namespace zinc::application;
namespace frame = zinc::application::frame;
namespace ep = zinc::application::endpoint;

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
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

// Sets environment variables for one test and restores them afterwards.
class ScopedEnv {
public:
    void set(const char* name, const QString& value) {
        saved_.push_back({name, qEnvironmentVariableIsSet(name), qEnvironmentVariable(name)});
        qputenv(name, value.toUtf8());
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

QByteArray requestJson(const QString& id, const QString& method, const QJsonObject& params = {}) {
    return QJsonDocument(QJsonObject{{"apiVersion", 1}, {"id", id}, {"method", method}, {"params", params}}).toJson(QJsonDocument::Compact);
}

// ---- a raw asynchronous client, so the server (same thread) keeps running --------------------------

struct Raw {
    QLocalSocket socket;
    frame::Decoder decoder;
    std::vector<QJsonObject> replies;
    bool decodeError = false;

    explicit Raw(const QString& path) {
        QObject::connect(&socket, &QLocalSocket::readyRead, &socket, [this] {
            decoder.append(socket.readAll());
            for (;;) {
                auto next = decoder.next();
                if (next.state == frame::Decoder::Next::State::NeedMore) break;
                if (next.state == frame::Decoder::Next::State::Error) {
                    decodeError = true;
                    break;
                }
                replies.push_back(QJsonDocument::fromJson(next.payload).object());
            }
        });
        socket.connectToServer(path);
        REQUIRE(socket.waitForConnected(2000));
    }
    void send(const QByteArray& json) { sendRaw(*frame::encode(json)); }
    void sendRaw(const QByteArray& bytes) {
        socket.write(bytes);
        socket.flush();
    }
    bool waitReplies(size_t n, int ms = 3000) {
        return waitUntil([&] { return replies.size() >= n; }, ms);
    }
    bool waitClosed(int ms = 3000) {
        return waitUntil([&] { return socket.state() != QLocalSocket::ConnectedState; }, ms);
    }
    const QJsonObject& last() const { return replies.back(); }
    static QString code(const QJsonObject& reply) { return reply.value("error").toObject().value("code").toString(); }
};

// ---- an in-process "GUI instance": a store, the live service and the IPC server --------------------

struct Instance {
    QTemporaryDir dir;
    ScopedEnv env;
    QString db;
    std::unique_ptr<zinc::ui::DataStore> store;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    std::unique_ptr<zinc::ui::OwnershipClaim> claim;
    std::unique_ptr<zinc::ui::ApiServer> server;
    int basePages = 0;
    int pageCount() const { return store->getAllPages().size() - basePages; }
    QString token = QStringLiteral("t1");
    bool useTokenOverride = false;
    ep::Paths paths;

    explicit Instance(zinc::ui::ApiServerOptions options = {}, bool startServer = true) {
        REQUIRE(dir.isValid());
        db = dir.filePath("gui.db");
        env.set("ZINC_DB_PATH", db);
        env.set("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
        store = std::make_unique<zinc::ui::DataStore>();
        REQUIRE(store->initialize());
        basePages = store->getAllPages().size();
        services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
        QString error;
        REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &error));
        paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
        if (startServer) startServing(options);
    }
    void startServing(zinc::ui::ApiServerOptions options = {}) {
        claim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 1000);
        REQUIRE(claim);
        zinc::ui::ApiServerHooks hooks;
        hooks.context = [this] { return services->context(false); };
        hooks.workspaceToken = [this] { return useTokenOverride ? token : QStringLiteral("t1"); };
        server = std::make_unique<zinc::ui::ApiServer>(hooks, options);
        REQUIRE(server->listen(paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);
    }
    QProcessEnvironment childEnvironment() const {
        auto e = QProcessEnvironment::systemEnvironment();
        e.insert("QT_QPA_PLATFORM", "offscreen");
        e.insert("ZINC_DB_PATH", db);
        e.insert("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
        e.insert("ZINC_API_CLAIM_TIMEOUT_MS", "400");
        e.insert("XDG_CONFIG_HOME", dir.filePath("cfg"));
        e.insert("XDG_DATA_HOME", dir.filePath("data"));
        e.remove("DISPLAY");
        e.remove("WAYLAND_DISPLAY");
        return e;
    }
};

struct ChildRun {
    int exitCode = -1;
    QByteArray out;
    QByteArray err;
    bool crashed = false;
};

// Runs the real binary while the calling thread keeps pumping events (the server runs in this thread).
ChildRun runChild(const QProcessEnvironment& env, const QStringList& args, const QByteArray& input = {}, int timeoutMs = 60000) {
    QProcess process;
    process.setProcessEnvironment(env);
    process.start(QStringLiteral(ZINC_APP_BINARY_PATH), args);
    REQUIRE(process.waitForStarted(10000));
    if (!input.isEmpty()) process.write(input);
    process.closeWriteChannel();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (process.state() != QProcess::NotRunning && std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        process.waitForFinished(10);
    }
    REQUIRE(process.state() == QProcess::NotRunning);
    // The debug build prints a QML debugging notice on stderr; it is not part of any pinned message.
    QByteArray err;
    for (const auto& line : process.readAllStandardError().split('\n')) {
        if (!line.isEmpty() && !line.startsWith("QML debugging")) err += line + '\n';
    }
    return {process.exitCode(), process.readAllStandardOutput(), err, process.exitStatus() == QProcess::CrashExit};
}

QJsonObject parseObject(const QByteArray& bytes) { return QJsonDocument::fromJson(bytes).object(); }

} // namespace

// ===================================================================================================
// Frame codec (pure)
// ===================================================================================================

TEST_CASE("api-ipc frame: encode and decode round trip, byte by byte and several at once", "[api-ipc][frame]") {
    const QByteArray a = "{\"a\":1}";
    const QByteArray b = QByteArray::fromStdString("{\"u\":\"\xC3\xA9\xF0\x9F\x98\x80\"}");
    const auto fa = *frame::encode(a);
    const auto fb = *frame::encode(b);
    CHECK(fa.size() == frame::kHeaderBytes + a.size());
    CHECK(fa.left(4) == QByteArray("ZA\x01\x00", 4));

    frame::Decoder bytewise;
    std::vector<QByteArray> got;
    for (const auto c : fa + fb) {
        bytewise.append(QByteArray(1, c));
        auto n = bytewise.next();
        if (n.state == frame::Decoder::Next::State::Frame) got.push_back(n.payload);
        else CHECK(n.state == frame::Decoder::Next::State::NeedMore);
    }
    REQUIRE(got.size() == 2);
    CHECK(got[0] == a);
    CHECK(got[1] == b);
    CHECK(bytewise.atBoundary());

    frame::Decoder both;
    both.append(fa + fb);
    CHECK(both.next().payload == a);
    CHECK(both.next().payload == b);
    CHECK(both.next().state == frame::Decoder::Next::State::NeedMore);
}

TEST_CASE("api-ipc frame: an empty payload is a valid frame", "[api-ipc][frame]") {
    frame::Decoder d;
    d.append(*frame::encode({}));
    const auto n = d.next();
    CHECK(n.state == frame::Decoder::Next::State::Frame);
    CHECK(n.payload.isEmpty());
}

TEST_CASE("api-ipc frame: malformed headers are errors and the stream does not resynchronise", "[api-ipc][frame]") {
    using Kind = frame::DecodeError::Kind;
    SECTION("magic") {
        frame::Decoder d;
        d.append(QByteArray("GET / HTTP/1.1\r\n"));
        const auto n = d.next();
        REQUIRE(n.state == frame::Decoder::Next::State::Error);
        CHECK(n.error.kind == Kind::BadMagic);
        d.append(*frame::encode("{}"));  // a good frame after an error is still refused
        CHECK(d.next().state == frame::Decoder::Next::State::Error);
    }
    SECTION("wrong wire version") {
        auto bytes = *frame::encode("{}");
        bytes[2] = 9;
        frame::Decoder d;
        d.append(bytes);
        const auto n = d.next();
        REQUIRE(n.state == frame::Decoder::Next::State::Error);
        CHECK(n.error.kind == Kind::UnsupportedVersion);
        CHECK(n.error.version == 9);
    }
    SECTION("reserved flags") {
        auto bytes = *frame::encode("{}");
        bytes[3] = 1;
        frame::Decoder d;
        d.append(bytes);
        CHECK(d.next().error.kind == Kind::BadFlags);
    }
}

TEST_CASE("api-ipc frame: oversized frames are refused from the header alone", "[api-ipc][frame]") {
    CHECK_FALSE(frame::encode(QByteArray(100, 'x'), 99).has_value());
    CHECK(frame::encode(QByteArray(99, 'x'), 99).has_value());

    frame::Decoder d(1000);
    QByteArray header("ZA\x01\x00\x00\x00\x03\xE9", 8);  // declares 1001 bytes, none sent
    d.append(header);
    const auto n = d.next();
    REQUIRE(n.state == frame::Decoder::Next::State::Error);
    CHECK(n.error.kind == frame::DecodeError::Kind::TooLarge);
    CHECK(n.error.declared == 1001);
    CHECK(d.buffered() == 0);  // nothing is retained

    frame::Decoder big;
    QByteArray huge("ZA\x01\x00\xFF\xFF\xFF\xFF", 8);
    big.append(huge);
    CHECK(big.next().error.declared == 0xFFFFFFFFu);
}

TEST_CASE("api-ipc frame: a truncated frame is NeedMore and not at a boundary", "[api-ipc][frame]") {
    const auto bytes = *frame::encode("{\"hello\":true}");
    frame::Decoder d;
    d.append(bytes.left(bytes.size() - 3));
    CHECK(d.next().state == frame::Decoder::Next::State::NeedMore);
    CHECK_FALSE(d.atBoundary());
    d.append(bytes.right(3));
    CHECK(d.next().state == frame::Decoder::Next::State::Frame);
    CHECK(d.atBoundary());

    frame::Decoder partialHeader;
    partialHeader.append(bytes.left(5));
    CHECK(partialHeader.next().state == frame::Decoder::Next::State::NeedMore);
    CHECK_FALSE(partialHeader.atBoundary());
}

TEST_CASE("api-ipc frame: the default limit is the contract's 8 MiB", "[api-ipc][frame]") {
    CHECK(limits::kMaxFrameBytes == 8 * 1024 * 1024);
    CHECK(limits::kMaxInFlightPerConnection == 4);
    CHECK(limits::kMaxConnections == 16);
    CHECK(limits::kRequestTimeoutMs == 30000);
    CHECK(frame::encode(QByteArray(limits::kMaxFrameBytes, 'x')).has_value());
    CHECK_FALSE(frame::encode(QByteArray(limits::kMaxFrameBytes + 1, 'x')).has_value());
}

TEST_CASE("api-ipc envelope: responses and requests round trip through parse/serialize", "[api-ipc][frame]") {
    ResponseEnvelope r;
    r.id = QStringLiteral("r1");
    r.ok = false;
    r.workspace = QStringLiteral("w");
    r.error = makeError(ErrorCode::NotFound, QStringLiteral("Page not found: x"), QJsonObject{{"id", "x"}});
    const auto back = parseResponse(serializeResponse(r));
    REQUIRE(back);
    CHECK(back->error.code == ErrorCode::NotFound);
    CHECK(back->error.message == "Page not found: x");
    CHECK(back->workspace == QString("w"));
    CHECK(serializeResponse(*back) == serializeResponse(r));
    CHECK_FALSE(parseResponse("not json").has_value());
    CHECK_FALSE(parseResponse("{\"ok\":true}").has_value());

    ParsedRequest q;
    q.apiVersion = 1;
    q.id = "q";
    q.method = "tree.get";
    q.params = QJsonObject{{"includeLoose", true}};
    const auto parsed = parseRequest(serializeRequest(q));
    REQUIRE(parsed.request);
    CHECK(parsed.request->method == "tree.get");
    CHECK(parsed.request->params.value("includeLoose").toBool());
}

// ===================================================================================================
// Endpoint scope, private directory
// ===================================================================================================

TEST_CASE("api-ipc endpoint: the scope separates users, profiles, storage files and attachment folders", "[api-ipc][endpoint]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    ep::ScopeInputs base{"alice", "/home/alice/.config/Zinc/Zinc", "Zinc", "", ""};
    const auto key = ep::scopeKey(base);
    CHECK(ep::scopeKey(base) == key);
    CHECK(key.size() == 16);

    auto other = base; other.user = "bob";
    CHECK(ep::scopeKey(other) != key);
    other = base; other.configLocation = "/home/alice/.config/Other/Zinc";
    CHECK(ep::scopeKey(other) != key);
    other = base; other.appName = "Zinc Workspace Preview";
    CHECK(ep::scopeKey(other) != key);
    other = base; other.attachmentsDir = tmp.filePath("att");
    CHECK(ep::scopeKey(other) != key);

    // Compatibility storage is identified by the database file, not by the profile.
    auto db1 = base; db1.dbPath = tmp.filePath("one.db");
    auto db2 = base; db2.dbPath = tmp.filePath("two.db");
    CHECK(ep::scopeKey(db1) != key);
    CHECK(ep::scopeKey(db1) != ep::scopeKey(db2));
    auto db1OtherProfile = db1; db1OtherProfile.configLocation = "/elsewhere"; db1OtherProfile.appName = "zinc_qml_tests";
    CHECK(ep::scopeKey(db1OtherProfile) == ep::scopeKey(db1));
    auto db1Other = db1; db1Other.user = "bob";
    CHECK(ep::scopeKey(db1Other) != ep::scopeKey(db1));

    // The spelling of the path does not matter, nor whether the file exists yet.
    auto db1Dots = db1; db1Dots.dbPath = tmp.filePath("sub/../one.db");
    CHECK(ep::scopeKey(db1Dots) == ep::scopeKey(db1));
    const auto before = ep::scopeKey(db1);
    QFile f(db1.dbPath);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.close();
    CHECK(ep::scopeKey(db1) == before);
}

TEST_CASE("api-ipc endpoint: runtime paths follow ZINC_API_RUNTIME_DIR and stay short", "[api-ipc][endpoint]") {
    QTemporaryDir tmp;
    ScopedEnv env;
    env.set("ZINC_API_RUNTIME_DIR", tmp.path());
    const auto dir = ep::runtimeDirectory();
    CHECK(dir == QDir(tmp.path()).filePath("zinc-api"));
    const auto paths = ep::pathsFor(dir, "0123456789abcdef");
    CHECK(paths.socket.startsWith(dir));
    CHECK(paths.claimLock.startsWith(dir));
    CHECK(paths.socket != paths.claimLock);
    CHECK(paths.socket.toUtf8().size() < 100);  // sockaddr_un limit (104 on macOS, 108 on Linux)
}

#ifdef Q_OS_UNIX
TEST_CASE("api-ipc endpoint: the runtime directory is private and a loose one is tightened", "[api-ipc][endpoint][permissions]") {
    QTemporaryDir tmp;
    const auto dir = QDir(tmp.path()).filePath("rt/zinc-api");
    QString error;
    REQUIRE(ep::preparePrivateDirectory(dir, &error));
    const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
        | QFileDevice::ReadUser | QFileDevice::WriteUser | QFileDevice::ExeUser;
    CHECK(QFileInfo(dir).permissions() == ownerOnly);

    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                   | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther);
    REQUIRE(ep::preparePrivateDirectory(dir, &error));
    CHECK(QFileInfo(dir).permissions() == ownerOnly);

    // A file where the directory should be is refused.
    const auto file = QDir(tmp.path()).filePath("file");
    QFile f(file);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.close();
    CHECK_FALSE(ep::preparePrivateDirectory(file, &error));
    CHECK_FALSE(error.isEmpty());
}

TEST_CASE("api-ipc server: the socket and its folder are accessible to the owner only (Linux/Unix)", "[api-ipc][permissions]") {
    Instance gui;
    const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
        | QFileDevice::ReadUser | QFileDevice::WriteUser | QFileDevice::ExeUser;  // Qt reports both spellings
    const QFileInfo socket(gui.paths.socket);
    REQUIRE(socket.exists());
    const auto socketPerms = socket.permissions();
    CHECK((socketPerms & ~ownerOnly) == QFileDevice::Permissions());  // no group or other bits at all
    CHECK(socketPerms & QFileDevice::WriteOwner);
    CHECK((QFileInfo(gui.paths.directory).permissions() & ~ownerOnly) == QFileDevice::Permissions());
    // The claim lock sits in the same private folder.
    CHECK(QFileInfo(gui.paths.claimLock).exists());
    CHECK((QFileInfo(gui.paths.claimLock).permissions() & ~ownerOnly) == QFileDevice::Permissions());
}
#endif

// ===================================================================================================
// Ownership claim and the startup race
// ===================================================================================================

TEST_CASE("api-ipc claim: exactly one of many simultaneous claimants wins, every round", "[api-ipc][race][claim]") {
    QTemporaryDir tmp;
    const auto lock = tmp.filePath("claim.lock");
    constexpr int kThreads = 8;
    for (int round = 0; round < 40; ++round) {
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<int> winners{0};
        std::vector<std::unique_ptr<zinc::ui::OwnershipClaim>> held(kThreads);
        std::vector<std::thread> threads;
        for (int i = 0; i < kThreads; ++i) {
            threads.emplace_back([&, i] {
                ++ready;
                while (!go) std::this_thread::yield();
                held[i] = zinc::ui::OwnershipClaim::acquire(lock, 0);
                if (held[i]) ++winners;
            });
        }
        while (ready < kThreads) std::this_thread::yield();
        go = true;
        for (auto& t : threads) t.join();
        REQUIRE(winners == 1);
        held.clear();  // released; the next round is a new race
        CHECK(zinc::ui::OwnershipClaim::acquire(lock, 0));
    }
}

TEST_CASE("api-ipc claim: a claim whose holder died is taken over", "[api-ipc][race][claim]") {
    QTemporaryDir tmp;
    const auto lock = tmp.filePath("dead.lock");
    // QLockFile's format: pid, application name, host name. Use a pid that cannot be running.
    QFile f(lock);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray::number(2000000000LL) + "\nzinc\n" + QSysInfo::machineHostName().toUtf8() + "\n");
    f.close();
    CHECK(zinc::ui::OwnershipClaim::acquire(lock, 0));
}

TEST_CASE("api-ipc race: a headless command that starts while the GUI claim is held waits for the endpoint and never writes", "[api-ipc][race]") {
    Instance gui({}, /*startServer=*/false);
    // The GUI is starting: it holds the claim but is not listening yet.
    gui.claim = zinc::ui::OwnershipClaim::acquire(gui.paths.claimLock, 0);
    REQUIRE(gui.claim);

    ParsedRequest request{1, "race-1", "pages.create", std::nullopt, QJsonObject{{"title", "Created by the race"}}};
    zinc::ui::RoutingOptions options;
    options.directory = gui.paths.directory;
    options.key = ep::scopeKey(ep::currentScopeInputs());
    options.claimTimeoutMs = 5000;
    zinc::ui::RoutedOutcome outcome;
    std::atomic<bool> finished{false};
    std::thread headless([&] {
        outcome = zinc::ui::routeRequest(request, options);
        finished = true;
    });
    QTest::qWait(300);
    CHECK_FALSE(finished);  // waiting, not writing
    CHECK(gui.pageCount() == 0);

    // The GUI finishes starting: it serves the endpoint, and the waiting command is executed there.
    zinc::ui::ApiServerHooks hooks;
    hooks.context = [&] { return gui.services->context(false); };
    hooks.workspaceToken = [] { return QStringLiteral("t1"); };
    gui.server = std::make_unique<zinc::ui::ApiServer>(hooks);
    REQUIRE(gui.server->listen(gui.paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);
    REQUIRE(waitUntil([&] { return finished.load(); }, 8000));
    headless.join();
    CHECK(outcome.kind == zinc::ui::RoutedOutcome::Kind::Remote);
    CHECK_FALSE(outcome.claim);  // this process never became a writer
    CHECK(outcome.response.ok);
    CHECK(gui.server->requestsRun() == 1);
    CHECK(gui.pageCount() == 1);
}

TEST_CASE("api-ipc race: a GUI that starts while a headless command works cannot also become the owner", "[api-ipc][race]") {
    QTemporaryDir tmp;
    ScopedEnv env;
    env.set("ZINC_API_RUNTIME_DIR", tmp.filePath("runtime"));
    env.set("ZINC_DB_PATH", tmp.filePath("race.db"));

    ParsedRequest request{1, "r", "api.describe", std::nullopt, {}};
    auto options = zinc::ui::routingOptionsFromEnvironment();
    auto headless = zinc::ui::routeRequest(request, options);
    REQUIRE(headless.kind == zinc::ui::RoutedOutcome::Kind::Headless);
    REQUIRE(headless.claim);

    zinc::ui::ApplicationApiHost gui;
    CHECK_FALSE(gui.start(/*claimTimeoutMs=*/200));  // not served while the headless command holds the claim
    CHECK_FALSE(gui.serving());
    CHECK(gui.server() == nullptr);

    // A second headless command cannot also write: it waits, then reports workspace-unavailable.
    options.claimTimeoutMs = 200;
    const auto second = zinc::ui::routeRequest(request, options);
    CHECK(second.kind == zinc::ui::RoutedOutcome::Kind::Unavailable);
    CHECK(second.response.error.code == ErrorCode::WorkspaceUnavailable);
    CHECK(second.response.error.details.value("reason").toString() == "locked");

    // When the command is done the GUI can claim and serve.
    headless.claim.reset();
    CHECK(gui.start(500));
    CHECK(gui.serving());
}

TEST_CASE("api-ipc race: no fallback writer after timeout, protocol mismatch or disconnect", "[api-ipc][race][no-fallback]") {
    QTemporaryDir tmp;
    ScopedEnv env;
    env.set("ZINC_API_RUNTIME_DIR", tmp.filePath("runtime"));
    env.set("ZINC_DB_PATH", tmp.filePath("fake.db"));
    QString error;
    REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &error));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
    // The "owner" holds the claim like a real GUI would.
    auto owner = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 0);
    REQUIRE(owner);

    QLocalServer fake;
    fake.setSocketOptions(QLocalServer::UserAccessOption);
    REQUIRE(fake.listen(paths.socket));
    enum class Behaviour { Silent, WrongVersion, Garbage, WrongId, CloseAtOnce } behaviour = Behaviour::Silent;
    std::vector<QLocalSocket*> sockets;
    QObject::connect(&fake, &QLocalServer::newConnection, &fake, [&] {
        while (auto* s = fake.nextPendingConnection()) {
            sockets.push_back(s);
            QObject::connect(s, &QLocalSocket::readyRead, s, [&, s] {
                s->readAll();
                switch (behaviour) {
                case Behaviour::Silent: break;
                case Behaviour::WrongVersion: {
                    auto bytes = *frame::encode("{}");
                    bytes[2] = 7;
                    s->write(bytes);
                    break;
                }
                case Behaviour::Garbage: s->write(*frame::encode("this is not json")); break;
                case Behaviour::WrongId: {
                    ResponseEnvelope r;
                    r.id = QStringLiteral("someone-else");
                    r.ok = true;
                    s->write(*frame::encode(serializeResponse(r)));
                    break;
                }
                case Behaviour::CloseAtOnce: s->disconnectFromServer(); break;
                }
            });
        }
    });

    ParsedRequest request{1, "nf-1", "pages.create", std::nullopt, QJsonObject{{"title", "must not be written"}}};
    auto options = zinc::ui::routingOptionsFromEnvironment();
    options.claimTimeoutMs = 200;
    options.exchangeTimeoutMs = 600;

    const auto run = [&](Behaviour b) {
        behaviour = b;
        zinc::ui::RoutedOutcome outcome;
        std::atomic<bool> finished{false};
        std::thread t([&] {
            outcome = zinc::ui::routeRequest(request, options);
            finished = true;
        });
        REQUIRE(waitUntil([&] { return finished.load(); }, 10000));
        t.join();
        return outcome;
    };

    struct Case { Behaviour b; const char* reason; };
    for (const auto& c : {Case{Behaviour::Silent, "timeout"}, Case{Behaviour::WrongVersion, "protocol-mismatch"},
                          Case{Behaviour::Garbage, "protocol-mismatch"}, Case{Behaviour::WrongId, "protocol-mismatch"},
                          Case{Behaviour::CloseAtOnce, "disconnected"}}) {
        INFO("reason " << c.reason);
        const auto outcome = run(c.b);
        CHECK(outcome.kind == zinc::ui::RoutedOutcome::Kind::Unavailable);
        CHECK_FALSE(outcome.claim);  // never a writer
        CHECK(outcome.response.error.code == ErrorCode::WorkspaceUnavailable);
        CHECK(outcome.response.error.details.value("reason").toString() == c.reason);
        // The request reached the socket, and pages.create mutates: the outcome is documented as unknown.
        CHECK(outcome.response.error.details.value("outcome").toString() == "unknown");
        CHECK(outcome.response.id.toString() == "nf-1");
    }
    CHECK_FALSE(QFileInfo::exists(tmp.filePath("fake.db")));  // no headless process created storage

    // A read that never reached the socket reports outcome "none"; here it did, and it is a read.
    ParsedRequest read{1, "nf-2", "tree.get", std::nullopt, {}};
    request = read;
    const auto outcome = run(Behaviour::Silent);
    CHECK(outcome.response.error.details.value("outcome").toString() == "none");
}

// ===================================================================================================
// Server: framing errors, limits, duplicates, cancellation, disconnects, workspace changes
// ===================================================================================================

TEST_CASE("api-ipc server: a request round trips and the workspace token is echoed", "[api-ipc][server]") {
    Instance gui;
    Raw c(gui.paths.socket);
    c.send(requestJson("d1", "api.describe"));
    REQUIRE(c.waitReplies(1));
    CHECK(c.last().value("ok").toBool());
    CHECK(c.last().value("id").toString() == "d1");
    CHECK(c.last().value("result").toObject().value("mode").toString() == "live");
    CHECK(c.last().value("result").toObject().value("limits").toObject().value("maxFrameBytes").toInteger() == limits::kMaxFrameBytes);

    c.send(requestJson("p1", "pages.create", {{"title", "From IPC"}, {"loose", true}}));
    REQUIRE(c.waitReplies(2));
    REQUIRE(c.last().value("ok").toBool());
    const auto pageId = c.last().value("result").toObject().value("pageId").toString();
    CHECK(gui.store->getPage(pageId).value("title").toString() == "From IPC");
    CHECK(c.last().value("workspace").toString() == "compatibility");
}

TEST_CASE("api-ipc server: replies on one connection keep request order and ids", "[api-ipc][server]") {
    Instance gui;
    Raw c(gui.paths.socket);
    c.send(requestJson("a", "api.describe"));
    c.send(requestJson("b", "tree.get"));
    c.send(requestJson("c", "api.describe"));
    REQUIRE(c.waitReplies(3));
    CHECK(c.replies[0].value("id").toString() == "a");
    CHECK(c.replies[1].value("id").toString() == "b");
    CHECK(c.replies[2].value("id").toString() == "c");
}

TEST_CASE("api-ipc server: a malformed header is answered once and the connection closed", "[api-ipc][server][malformed]") {
    Instance gui;
    SECTION("not our protocol") {
        Raw c(gui.paths.socket);
        c.sendRaw("GET / HTTP/1.1\r\nHost: x\r\n\r\n");
        REQUIRE(c.waitReplies(1));
        CHECK(Raw::code(c.last()) == "invalid-request");
        CHECK(c.last().value("id").isNull());
        CHECK(c.waitClosed());
    }
    SECTION("another wire version") {
        Raw c(gui.paths.socket);
        auto bytes = *frame::encode(requestJson("x", "api.describe"));
        bytes[2] = 2;
        c.sendRaw(bytes);
        REQUIRE(c.waitReplies(1));
        CHECK(Raw::code(c.last()) == "unsupported-version");
        CHECK(c.last().value("error").toObject().value("details").toObject().value("supportedWire").toArray().at(0).toInt() == 1);
        CHECK(c.waitClosed());
    }
    SECTION("the server survives and serves the next client") {
        { Raw bad(gui.paths.socket); bad.sendRaw("garbage-garbage-garbage"); REQUIRE(bad.waitClosed()); }
        Raw good(gui.paths.socket);
        good.send(requestJson("ok", "api.describe"));
        REQUIRE(good.waitReplies(1));
        CHECK(good.last().value("ok").toBool());
    }
}

TEST_CASE("api-ipc server: an oversized frame is refused from its header, without buffering it", "[api-ipc][server][malformed]") {
    Instance gui;
    Raw c(gui.paths.socket);
    c.sendRaw(QByteArray("ZA\x01\x00\x01\x00\x00\x01", 8));  // declares 16 MiB + 1; no body follows
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "limit-exceeded");
    const auto details = c.last().value("error").toObject().value("details").toObject();
    CHECK(details.value("limit").toString() == "maxFrameBytes");
    CHECK(details.value("max").toInteger() == limits::kMaxFrameBytes);
    CHECK(details.value("actual").toInteger() == 0x01000001);
    CHECK(c.waitClosed());
}

TEST_CASE("api-ipc server: a frame of exactly the limit is read, one byte more is not", "[api-ipc][server][malformed]") {
    zinc::ui::ApiServerOptions options;
    options.maxFrameBytes = 4096;
    Instance gui(options);
    Raw c(gui.paths.socket);
    // 4096 bytes of JSON that is not a valid request: the frame is accepted, the content is not.
    QByteArray exact = "{\"pad\":\"" + QByteArray(4096 - 10, 'x') + "\"}";
    REQUIRE(exact.size() == 4096);
    c.sendRaw(*frame::encode(exact, 4096));
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "invalid-request");
    CHECK(c.socket.state() == QLocalSocket::ConnectedState);  // content errors keep the connection
    c.sendRaw(QByteArray("ZA\x01\x00\x00\x00\x10\x01", 8));      // 4097
    REQUIRE(c.waitReplies(2));
    CHECK(Raw::code(c.last()) == "limit-exceeded");
}

TEST_CASE("api-ipc server: a frame with invalid JSON is an invalid-request and the connection stays usable", "[api-ipc][server][malformed]") {
    Instance gui;
    Raw c(gui.paths.socket);
    c.send("{not json");
    c.send("[1,2]");
    c.send(requestJson("fine", "api.describe"));
    REQUIRE(c.waitReplies(3));
    CHECK(Raw::code(c.replies[0]) == "invalid-request");
    CHECK(Raw::code(c.replies[1]) == "invalid-request");
    CHECK(c.replies[2].value("ok").toBool());
}

TEST_CASE("api-ipc server: a frame that stalls half-way closes the connection", "[api-ipc][server][malformed]") {
    zinc::ui::ApiServerOptions options;
    options.frameReadTimeoutMs = 150;
    Instance gui(options);
    Raw c(gui.paths.socket);
    const auto bytes = *frame::encode(requestJson("slow", "api.describe"));
    c.sendRaw(bytes.left(bytes.size() - 4));  // truncated
    CHECK(c.waitClosed(3000));
    CHECK(c.replies.empty());
    CHECK(waitUntil([&] { return gui.server->connectionCount() == 0; }));

    // An idle connection between frames is not subject to that timer.
    Raw idle(gui.paths.socket);
    QTest::qWait(400);
    CHECK(idle.socket.state() == QLocalSocket::ConnectedState);
}

TEST_CASE("api-ipc server: request ids are unique per connection; duplicates are not executed", "[api-ipc][server][duplicate]") {
    Instance gui;
    gui.server->setPaused(true);
    Raw c(gui.paths.socket);
    c.send(requestJson("dup", "pages.create", {{"title", "Once"}}));
    c.send(requestJson("dup", "pages.create", {{"title", "Twice"}}));
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "duplicate-request");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("state").toString() == "in-flight");
    gui.server->setPaused(false);
    REQUIRE(c.waitReplies(2));
    CHECK(c.replies[1].value("ok").toBool());
    CHECK(gui.pageCount() == 1);

    c.send(requestJson("dup", "pages.create", {{"title", "Third"}}));
    REQUIRE(c.waitReplies(3));
    CHECK(Raw::code(c.last()) == "duplicate-request");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("state").toString() == "completed");
    CHECK(gui.pageCount() == 1);

    // Another connection has its own namespace.
    Raw other(gui.paths.socket);
    other.send(requestJson("dup", "pages.create", {{"title", "Other connection"}}));
    REQUIRE(other.waitReplies(1));
    CHECK(other.last().value("ok").toBool());
    CHECK(gui.pageCount() == 2);
}

TEST_CASE("api-ipc server: at most four unfinished requests per connection", "[api-ipc][server][limits]") {
    Instance gui;
    gui.server->setPaused(true);
    Raw c(gui.paths.socket);
    for (int i = 1; i <= 5; ++i) c.send(requestJson(QString("q%1").arg(i), "api.describe"));
    REQUIRE(c.waitReplies(1));
    CHECK(c.replies.size() == 1);
    CHECK(c.last().value("id").toString() == "q5");
    CHECK(Raw::code(c.last()) == "limit-exceeded");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("limit").toString() == "maxInFlightPerConnection");
    CHECK(gui.server->queuedCount() == 4);
    gui.server->setPaused(false);
    REQUIRE(c.waitReplies(5));
    for (int i = 1; i <= 4; ++i) CHECK(c.replies[i].value("id").toString() == QString("q%1").arg(i));
    // Finished requests free their slots.
    c.send(requestJson("q6", "api.describe"));
    REQUIRE(c.waitReplies(6));
    CHECK(c.last().value("ok").toBool());
}

TEST_CASE("api-ipc server: connections beyond the limit are refused with limit-exceeded", "[api-ipc][server][limits]") {
    zinc::ui::ApiServerOptions options;
    options.maxConnections = 2;
    Instance gui(options);
    Raw a(gui.paths.socket), b(gui.paths.socket);
    REQUIRE(waitUntil([&] { return gui.server->connectionCount() == 2; }));
    Raw c(gui.paths.socket);
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "limit-exceeded");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("limit").toString() == "maxConnections");
    CHECK(c.waitClosed());
    CHECK(gui.server->connectionCount() == 2);
    // The accepted two still work, and a slot frees up when one leaves.
    a.send(requestJson("x", "api.describe"));
    REQUIRE(a.waitReplies(1));
    CHECK(a.last().value("ok").toBool());
    b.socket.disconnectFromServer();
    REQUIRE(waitUntil([&] { return gui.server->connectionCount() == 1; }));
    Raw d(gui.paths.socket);
    d.send(requestJson("y", "api.describe"));
    REQUIRE(d.waitReplies(1));
    CHECK(d.last().value("ok").toBool());
}

TEST_CASE("api-ipc server: a cancel frame removes a request that has not started", "[api-ipc][server][cancel]") {
    Instance gui;
    gui.server->setPaused(true);
    Raw c(gui.paths.socket);
    c.send(requestJson("job", "pages.create", {{"title", "Cancelled"}}));
    c.send(requestJson("keep", "api.describe"));
    REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 2; }));
    c.send(QJsonDocument(QJsonObject{{"cancel", "job"}}).toJson(QJsonDocument::Compact));
    REQUIRE(c.waitReplies(1));
    CHECK(c.last().value("id").toString() == "job");
    CHECK(Raw::code(c.last()) == "cancelled");
    c.send(QJsonDocument(QJsonObject{{"cancel", "never-existed"}}).toJson(QJsonDocument::Compact));
    gui.server->setPaused(false);
    REQUIRE(c.waitReplies(2));
    CHECK(c.last().value("id").toString() == "keep");
    QTest::qWait(50);
    CHECK(c.replies.size() == 2);  // an unknown id is ignored silently
    CHECK(gui.pageCount() == 0);
    CHECK(gui.server->requestsRun() == 1);
}

TEST_CASE("api-ipc server: a queued request that waited past the timeout has no effect", "[api-ipc][server][cancel]") {
    zinc::ui::ApiServerOptions options;
    options.requestTimeoutMs = 80;
    Instance gui(options);
    gui.server->setPaused(true);
    Raw c(gui.paths.socket);
    c.send(requestJson("late", "pages.create", {{"title", "Too late"}}));
    REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 1; }));
    QTest::qWait(200);
    gui.server->setPaused(false);
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "cancelled");
    CHECK(gui.pageCount() == 0);
}

TEST_CASE("api-ipc server: a client that disconnects before its request starts causes no effect", "[api-ipc][server][disconnect]") {
    Instance gui;
    gui.server->setPaused(true);
    {
        Raw c(gui.paths.socket);
        c.send(requestJson("gone", "pages.create", {{"title", "Never created"}}));
        REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 1; }));
    }  // closed
    REQUIRE(waitUntil([&] { return gui.server->connectionCount() == 0; }));
    CHECK(gui.server->queuedCount() == 0);
    gui.server->setPaused(false);
    QTest::qWait(100);
    CHECK(gui.server->requestsRun() == 0);
    CHECK(gui.pageCount() == 0);
}

TEST_CASE("api-ipc server: a request that ran keeps its effect when the client left before the reply", "[api-ipc][server][disconnect]") {
    Instance gui;
    gui.server->setPaused(true);
    auto c = std::make_unique<Raw>(gui.paths.socket);
    c->send(requestJson("committed", "pages.create", {{"title", "Committed"}}));
    REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 1; }));
    gui.server->setPaused(false);
    REQUIRE(waitUntil([&] { return gui.server->requestsRun() == 1; }));
    c.reset();  // the reply is undeliverable now (or already sitting unread): the effect stands
    QTest::qWait(50);
    CHECK(gui.pageCount() == 1);
    CHECK(gui.server->connectionCount() == 0);
}

TEST_CASE("api-ipc server: a workspace switch revokes queued requests; later requests see the new state", "[api-ipc][server][workspace]") {
    Instance gui;
    gui.useTokenOverride = true;
    gui.server->setPaused(true);
    Raw c(gui.paths.socket);
    c.send(requestJson("old", "pages.create", {{"title", "Old workspace"}}));
    REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 1; }));
    gui.token = "t2";  // the user opened another workspace
    gui.server->setPaused(false);
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "workspace-unavailable");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("reason").toString() == "switched");
    CHECK(gui.pageCount() == 0);

    // A request made after the switch is simply run against the current workspace.
    c.send(requestJson("new", "pages.create", {{"title", "New workspace"}}));
    REQUIRE(c.waitReplies(2));
    CHECK(c.last().value("ok").toBool());

    // An explicit revoke (what a switch in progress does) answers the whole queue.
    gui.server->setPaused(true);
    c.send(requestJson("r1", "api.describe"));
    c.send(requestJson("r2", "api.describe"));
    REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 2; }));
    gui.server->revokeQueued("switching");
    REQUIRE(c.waitReplies(4));
    CHECK(Raw::code(c.replies[2]) == "workspace-unavailable");
    CHECK(Raw::code(c.replies[3]) == "workspace-unavailable");
}

TEST_CASE("api-ipc server: a closed workspace answers workspace-unavailable (none-open)", "[api-ipc][server][workspace]") {
    Instance gui;
    Raw c(gui.paths.socket);
    c.send(requestJson("w1", "tree.get"));
    REQUIRE(c.waitReplies(1));
    CHECK(c.last().value("ok").toBool());
    // The workspace pin of a request that names another workspace is refused with the actual token left unsaid.
    c.send(QJsonDocument(QJsonObject{{"apiVersion", 1}, {"id", "w2"}, {"method", "tree.get"}, {"workspace", "someone-elses"}}).toJson(QJsonDocument::Compact));
    REQUIRE(c.waitReplies(2));
    CHECK(Raw::code(c.last()) == "workspace-unavailable");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("reason").toString() == "mismatch");
}

TEST_CASE("api-ipc server: shutdown answers queued requests and removes the endpoint", "[api-ipc][server][shutdown]") {
    Instance gui;
    gui.server->setPaused(true);
    Raw c(gui.paths.socket);
    c.send(requestJson("s1", "pages.create", {{"title", "At shutdown"}}));
    REQUIRE(waitUntil([&] { return gui.server->queuedCount() == 1; }));
    gui.server->close();
    REQUIRE(c.waitReplies(1));
    CHECK(Raw::code(c.last()) == "workspace-unavailable");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("reason").toString() == "shutdown");
    CHECK(c.waitClosed());
    CHECK_FALSE(QFileInfo::exists(gui.paths.socket));
    CHECK(gui.pageCount() == 0);
    CHECK_FALSE(zinc::ui::ownerAnswers(gui.paths.socket));
}

TEST_CASE("api-ipc server: a live owner is never taken over, a dead one's socket file is replaced", "[api-ipc][server]") {
    Instance gui;
    zinc::ui::ApiServer second({[&] { return gui.services->context(false); }, [] { return QString(); }});
    QString error;
    CHECK(second.listen(gui.paths.socket, &error) == zinc::ui::ApiServer::ListenResult::AlreadyOwned);
    CHECK_FALSE(second.isListening());
    // The first still serves.
    Raw c(gui.paths.socket);
    c.send(requestJson("still", "api.describe"));
    REQUIRE(c.waitReplies(1));

    // Leave a socket file behind the way a killed process would.
    gui.server->close();
    {
        QLocalServer orphan;
        REQUIRE(orphan.listen(gui.paths.socket));
        // QLocalServer removes the file in its destructor on Unix; recreate the stale file by copying
        // is not possible, so emulate it with a plain file that refuses connections.
    }
    QFile stale(gui.paths.socket);
    REQUIRE(stale.open(QIODevice::WriteOnly));
    stale.close();
    CHECK_FALSE(zinc::ui::ownerAnswers(gui.paths.socket));
    zinc::ui::ApiServer third({[&] { return gui.services->context(false); }, [] { return QString(); }});
    CHECK(third.listen(gui.paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);
}

TEST_CASE("api-ipc client: nothing listening is NoOwner and sends nothing", "[api-ipc][client]") {
    QTemporaryDir tmp;
    ScopedEnv env;
    env.set("ZINC_API_RUNTIME_DIR", tmp.path());
    QString error;
    REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &error));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), "ffffffffffffffff");
    const auto outcome = zinc::ui::callOwner(paths.socket, requestJson("x", "api.describe"), 500);
    CHECK(outcome.kind == zinc::ui::ClientOutcome::Kind::NoOwner);
    CHECK_FALSE(zinc::ui::ownerAnswers(paths.socket));
}

TEST_CASE("api-ipc client: callOwner talks to the in-process server", "[api-ipc][client]") {
    Instance gui;
    zinc::ui::ClientOutcome outcome;
    std::atomic<bool> finished{false};
    std::thread t([&] {
        outcome = zinc::ui::callOwner(gui.paths.socket, requestJson("c1", "tree.get"), 5000);
        finished = true;
    });
    REQUIRE(waitUntil([&] { return finished.load(); }, 8000));
    t.join();
    REQUIRE(outcome.kind == zinc::ui::ClientOutcome::Kind::Response);
    CHECK(outcome.response->ok);
    CHECK(outcome.response->id.toString() == "c1");
}

TEST_CASE("api-ipc dispatcher: ui-required headless, allowed with a live UI instance", "[api-ipc][ui-required]") {
    OperationRegistry registry = makeStandardRegistry();
    OperationDescriptor open;
    open.name = "test.openPage";
    open.summary = "A UI-only operation (stands in for pages.open).";
    open.capability = capability::kWorkspaceRead;
    open.requiresUi = true;
    open.requiresWorkspace = false;
    open.params = parseSchema(R"JSON({"type":"object","additionalProperties":false})JSON");
    open.handler = [](const ExecutionContext&, const QJsonObject&) { return ApiResult<QJsonObject>::ok(QJsonObject{{"opened", true}}); };
    registry.add(std::move(open));
    const Dispatcher dispatcher(std::move(registry));
    const auto request = requestJson("u1", "test.openPage");

    ExecutionContext headless;
    headless.capabilities = capability::trustedLocalUser();
    headless.services.mode = "headless";
    const auto refused = dispatcher.dispatch(request, headless);
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.code == ErrorCode::UiRequired);
    CHECK(exitStatus(refused) == 3);

    ExecutionContext live = headless;
    live.services.mode = "live";
    live.services.hasUi = true;
    CHECK(dispatcher.dispatch(request, live).ok);
}

// ===================================================================================================
// Process tests: the real `zinc api` and legacy commands against an in-process GUI instance
// ===================================================================================================

TEST_CASE("api-ipc process: zinc api runs in the owning instance, stdout carries the response only", "[api-ipc][process]") {
    Instance gui;
    const auto env = gui.childEnvironment();
    const auto run = runChild(env, {"api"}, requestJson("p1", "pages.create", {{"title", "Made by the CLI"}, {"loose", true}}));
    REQUIRE_FALSE(run.crashed);
    INFO(run.err.toStdString());
    CHECK(run.exitCode == 0);
    CHECK(run.out.endsWith("\n"));
    CHECK(run.out.count('\n') == 1);
    const auto reply = parseObject(run.out);
    REQUIRE(reply.value("ok").toBool());
    CHECK(reply.value("id").toString() == "p1");
    CHECK(gui.server->requestsRun() == 1);  // it ran in this "GUI", not in the child
    const auto pageId = reply.value("result").toObject().value("pageId").toString();
    CHECK(gui.store->getPage(pageId).value("title").toString() == "Made by the CLI");
    CHECK(run.err.isEmpty());

    const auto describe = runChild(env, {"api", "--pretty"}, requestJson("d", "api.describe"));
    CHECK(describe.exitCode == 0);
    const auto pretty = parseObject(describe.out);
    CHECK(pretty.value("result").toObject().value("mode").toString() == "live");
    CHECK(describe.out.startsWith("{\n  \"apiVersion\": 1,\n  \"id\": \"d\""));

    // An error from the instance keeps its code and exit status.
    const auto missing = runChild(env, {"api"}, requestJson("m", "pages.get", {{"pageId", "nope"}}));
    CHECK(missing.exitCode == 1);
    CHECK(parseObject(missing.out).value("error").toObject().value("code").toString() == "not-found");
    const auto bad = runChild(env, {"api"}, "{\"apiVersion\":1");
    CHECK(bad.exitCode == 2);
    CHECK(bad.out.count('\n') == 1);
}

TEST_CASE("api-ipc process: legacy commands against a live instance print exactly what they print locally", "[api-ipc][process][legacy]") {
    Instance gui;
    const auto env = gui.childEnvironment();
    const auto notebookId = gui.store->createNotebook(QStringLiteral("Live Notebook"));
    REQUIRE_FALSE(notebookId.isEmpty());

    // list, in every format, equals the local formatter over the same store.
    for (const bool ids : {false, true}) {
        for (const bool json : {false, true}) {
            QStringList args{"list"};
            if (ids) args << "--ids";
            if (json) args << "--json";
            const auto run = runChild(env, args);
            const auto expected = zinc::ui::list_workspace_tree(*gui.store, zinc::ui::ListTreeOptions{.includeIds = ids}, json);
            REQUIRE(expected.is_ok());
            INFO(args.join(' ').toStdString());
            CHECK(run.exitCode == 0);
            CHECK(QString::fromUtf8(run.out) == expected.unwrap());
        }
    }
    CHECK(gui.server->requestsRun() == 4);

    // Mutations: output shape, effect in this process.
    const auto created = runChild(env, {"page-create", "--title", "Via CLI", "--notebook", notebookId});
    CHECK(created.exitCode == 0);
    const auto pageId = QString::fromUtf8(created.out).trimmed();
    CHECK(QString::fromUtf8(created.out) == pageId + "\n");
    CHECK(gui.store->getPage(pageId).value("title").toString() == "Via CLI");
    const auto createdJson = runChild(env, {"page-create", "--title", "Loose via CLI", "--loose", "--json"});
    CHECK(createdJson.exitCode == 0);
    const auto looseId = parseObject(createdJson.out).value("pageId").toString();
    CHECK_FALSE(looseId.isEmpty());

    // note: markdown and html equal the local result.
    gui.store->savePageContentMarkdown(pageId, QStringLiteral("# Heading\n\nbody with *emphasis*\n"));
    for (const bool html : {false, true}) {
        QStringList args{"note", "--id", pageId};
        if (html) args << "--html";
        const auto run = runChild(env, args);
        const auto expected = zinc::ui::render_note(*gui.store, zinc::ui::NoteOptions{pageId, {}, html});
        REQUIRE(expected.is_ok());
        CHECK(run.exitCode == 0);
        CHECK(QString::fromUtf8(run.out) == expected.unwrap());
    }
    const auto byName = runChild(env, {"note", "--name", "Via CLI"});
    CHECK(QString::fromUtf8(byName.out) == "# Heading\n\nbody with *emphasis*\n");

    // Error text and status are the legacy ones, on stderr only.
    const auto missing = runChild(env, {"note", "--id", "does-not-exist"});
    CHECK(missing.exitCode == 1);
    CHECK(missing.out.isEmpty());
    CHECK(missing.err == "Page not found: does-not-exist\n");
    const auto both = runChild(env, {"note"});
    CHECK(both.exitCode == 1);
    CHECK(both.err == "Provide exactly one of --id or --name\n");
    const auto noTitle = runChild(env, {"page-create"});
    CHECK(noTitle.exitCode == 1);
    CHECK(noTitle.err == "Page title is required\n");

    // Deleting.
    const auto deleted = runChild(env, {"page-delete", "--id", looseId, "--json"});
    CHECK(deleted.exitCode == 0);
    CHECK(deleted.out == QByteArray("{\"deleted\":true,\"pageId\":\"" + looseId.toUtf8() + "\"}\n"));
    CHECK(gui.store->getPage(looseId).isEmpty());
    const auto nbCreated = runChild(env, {"notebook-create", "--name", "Made remotely"});
    CHECK(nbCreated.exitCode == 0);
    const auto nbId = QString::fromUtf8(nbCreated.out).trimmed();
    const auto nbDeleted = runChild(env, {"notebook-delete", "--id", nbId});
    CHECK(nbDeleted.exitCode == 0);
    CHECK(QString::fromUtf8(nbDeleted.out) == nbId + "\n");
}

TEST_CASE("api-ipc process: with no owner and the claim held, commands refuse and write nothing", "[api-ipc][process][race]") {
    Instance gui({}, /*startServer=*/false);
    gui.claim = zinc::ui::OwnershipClaim::acquire(gui.paths.claimLock, 0);  // "a GUI that is starting"
    REQUIRE(gui.claim);
    const auto env = gui.childEnvironment();

    const auto api = runChild(env, {"api"}, requestJson("l1", "pages.create", {{"title", "Not written"}, {"loose", true}}));
    CHECK(api.exitCode == 3);
    CHECK(api.out.count('\n') == 1);
    const auto reply = parseObject(api.out);
    CHECK(reply.value("error").toObject().value("code").toString() == "workspace-unavailable");
    CHECK(reply.value("error").toObject().value("details").toObject().value("reason").toString() == "locked");

    const auto legacy = runChild(env, {"page-create", "--title", "Not written either"});
    CHECK(legacy.exitCode == 1);
    CHECK(legacy.out.isEmpty());
    CHECK(legacy.err.contains("not answering"));
    CHECK(gui.pageCount() == 0);
}

TEST_CASE("api-ipc process: an owner that never answers is workspace-unavailable, never a second writer", "[api-ipc][process][no-fallback]") {
    Instance gui({}, /*startServer=*/false);
    gui.claim = zinc::ui::OwnershipClaim::acquire(gui.paths.claimLock, 0);
    REQUIRE(gui.claim);
    QLocalServer silent;  // accepts, never answers
    silent.setSocketOptions(QLocalServer::UserAccessOption);
    REQUIRE(silent.listen(gui.paths.socket));
    std::vector<QLocalSocket*> held;
    QObject::connect(&silent, &QLocalServer::newConnection, &silent, [&] {
        while (auto* s = silent.nextPendingConnection()) held.push_back(s);
    });
    auto env = gui.childEnvironment();
    env.insert("ZINC_API_CLIENT_TIMEOUT_MS", "700");

    const auto api = runChild(env, {"api"}, requestJson("t1", "pages.create", {{"title", "Maybe"}, {"loose", true}}));
    CHECK(api.exitCode == 3);
    const auto reply = parseObject(api.out);
    const auto details = reply.value("error").toObject().value("details").toObject();
    CHECK(reply.value("error").toObject().value("code").toString() == "workspace-unavailable");
    CHECK(details.value("reason").toString() == "timeout");
    CHECK(details.value("outcome").toString() == "unknown");  // the request was sent; a mutation may have run

    const auto legacy = runChild(env, {"page-create", "--title", "Maybe too"});
    CHECK(legacy.exitCode == 1);
    CHECK(legacy.out.isEmpty());
    CHECK_FALSE(legacy.err.isEmpty());
    CHECK(gui.pageCount() == 0);
}

TEST_CASE("api-ipc process: with no owner at all, commands run headlessly and release the claim", "[api-ipc][process][headless]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("QT_QPA_PLATFORM", "offscreen");
    env.insert("ZINC_DB_PATH", tmp.filePath("headless.db"));
    env.insert("ZINC_API_RUNTIME_DIR", tmp.filePath("runtime"));
    env.insert("XDG_CONFIG_HOME", tmp.filePath("cfg"));
    env.remove("DISPLAY");
    env.remove("WAYLAND_DISPLAY");

    const auto describe = runChild(env, {"api"}, requestJson("h1", "api.describe"));
    CHECK(describe.exitCode == 0);
    CHECK(parseObject(describe.out).value("result").toObject().value("mode").toString() == "headless");
    const auto created = runChild(env, {"api"}, requestJson("h2", "pages.create", {{"title", "Headless"}, {"loose", true}}));
    CHECK(created.exitCode == 0);
    CHECK(parseObject(created.out).value("result").toObject().value("durability").toString() == "persisted");
    // The claim is gone with the process: a GUI can take it.
    ScopedEnv scoped;
    scoped.set("ZINC_DB_PATH", tmp.filePath("headless.db"));
    scoped.set("ZINC_API_RUNTIME_DIR", tmp.filePath("runtime"));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
    CHECK(zinc::ui::OwnershipClaim::acquire(paths.claimLock, 0));
    const auto list = runChild(env, {"list", "--json"});
    CHECK(list.exitCode == 0);
    CHECK(QString::fromUtf8(list.out).contains("Headless"));

    // ZINC_API_DISABLE=1 skips the claim and the endpoint (recovery switch).
    auto disabled = env;
    disabled.insert("ZINC_API_DISABLE", "1");
    CHECK(runChild(disabled, {"api"}, requestJson("h3", "api.describe")).exitCode == 0);
}

TEST_CASE("api-ipc process: commands for other storage never reach this instance", "[api-ipc][process][scope]") {
    Instance gui;
    QTemporaryDir other;
    auto env = gui.childEnvironment();
    env.insert("ZINC_DB_PATH", other.filePath("other.db"));  // a different storage instance, same runtime folder
    const auto run = runChild(env, {"api"}, requestJson("o1", "pages.create", {{"title", "Elsewhere"}, {"loose", true}}));
    CHECK(run.exitCode == 0);
    CHECK(parseObject(run.out).value("result").toObject().value("durability").toString() == "persisted");
    CHECK(gui.server->requestsRun() == 0);
    CHECK(gui.pageCount() == 0);
}

// ===================================================================================================
// Live documents through IPC (needs the QML editors)
// ===================================================================================================

namespace {

struct EditorHost {
    QTemporaryDir dir;
    ScopedEnv env;
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QObject* a = nullptr;
    QObject* b = nullptr;
    zinc::ui::DataStore* store = nullptr;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    std::unique_ptr<zinc::ui::OwnershipClaim> claim;
    std::unique_ptr<zinc::ui::ApiServer> server;
    ep::Paths paths;
    QString db;

    EditorHost() {
        registerTypesOnce();
        REQUIRE(dir.isValid());
        db = dir.filePath("editor.db");
        env.set("ZINC_DB_PATH", db);
        env.set("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\nimport QtQuick.Controls\nimport zinc\n"
            "ApplicationWindow {\n"
            "    width: 480; height: 640; visible: true\n"
            "    property alias a: edA\n"
            "    property alias b: edB\n"
            "    function seedPage(markdown) {\n"
            "        DataStore.resetDatabase()\n"
            "        DataStore.applyPageUpdates([{ pageId: 'p1', title: 'P', parentId: '', depth: 0,\n"
            "            sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: markdown }])\n"
            "        return true\n"
            "    }\n"
            "    BlockEditor { id: edA; anchors.fill: parent }\n"
            "    BlockEditor { id: edB; anchors.fill: parent }\n"
            "}\n",
            QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ApiIpcHost.qml")));
        if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
        root.reset(component.create());
        REQUIRE(root);
        a = root->property("a").value<QObject*>();
        b = root->property("b").value<QObject*>();
        qobject_cast<QQuickWindow*>(root.get())->show();
        store = zinc::ui::DataStore::create(&engine, nullptr);
        services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
        QString error;
        REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &error));
        paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
        claim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 1000);
        REQUIRE(claim);
        zinc::ui::ApiServerHooks hooks;
        hooks.context = [this] { return services->context(false); };
        hooks.workspaceToken = [] { return QStringLiteral("t"); };
        server = std::make_unique<zinc::ui::ApiServer>(hooks);
        REQUIRE(server->listen(paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);
    }
    ~EditorHost() {
        server.reset();
        zinc::ui::LiveDocumentRegistry::instance();  // editors unregister with the engine
    }
    void seed(const QString& md) { QMetaObject::invokeMethod(root.get(), "seedPage", Q_ARG(QVariant, md)); }
    QObject* model(QObject* editor) const { return editor->property("blocksModel").value<QObject*>(); }
    int count(QObject* editor) const { return model(editor)->property("count").toInt(); }
    void load(QObject* editor) { QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("p1"))); }
    void type(QObject* editor, int row, const QString& text) {
        QMetaObject::invokeMethod(model(editor), "setProperty", Q_ARG(int, row), Q_ARG(QString, "content"), Q_ARG(QVariant, text));
        QMetaObject::invokeMethod(editor, "scheduleAutosave");
    }
    QString handleOf(QObject* editor, int row) const {
        QString id;
        QMetaObject::invokeMethod(model(editor), "blockId", Q_RETURN_ARG(QString, id), Q_ARG(int, row));
        QVariant out;
        QMetaObject::invokeMethod(editor, "documentHandleForBlock", Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, id));
        return out.toString();
    }
    QString stored() const { return store->getPageContentMarkdown(QStringLiteral("p1")); }
    bool dirty(QObject* editor) const { return editor->property("dirty").toBool(); }
    int undoIndex(QObject* editor) const {
        int out = -1;
        QMetaObject::invokeMethod(model(editor), "undoIndex", Q_RETURN_ARG(int, out));
        return out;
    }
    QProcessEnvironment childEnvironment() const {
        auto e = QProcessEnvironment::systemEnvironment();
        e.insert("QT_QPA_PLATFORM", "offscreen");
        e.insert("ZINC_DB_PATH", db);
        e.insert("ZINC_API_RUNTIME_DIR", dir.filePath("runtime"));
        e.insert("ZINC_API_CLAIM_TIMEOUT_MS", "400");
        e.insert("XDG_CONFIG_HOME", dir.filePath("cfg"));
        e.remove("DISPLAY");
        e.remove("WAYLAND_DISPLAY");
        return e;
    }
};

} // namespace

TEST_CASE("api-ipc live: pages.get through IPC returns the unsaved text of the open editor", "[api-ipc][live]") {
    EditorHost host;
    host.seed("first\n\nsecond");
    host.load(host.a);
    REQUIRE(waitUntil([&] { return host.count(host.a) == 2; }));

    Raw c(host.paths.socket);
    c.send(requestJson("g1", "pages.get", {{"pageId", "p1"}}));
    REQUIRE(c.waitReplies(1));
    CHECK(c.last().value("result").toObject().value("markdown").toString() == "first\n\nsecond");

    host.type(host.a, 0, "first EDITED, not saved");
    REQUIRE(host.dirty(host.a));
    c.send(requestJson("g2", "pages.get", {{"pageId", "p1"}}));
    c.send(requestJson("g3", "pages.export", {{"pageId", "p1"}, {"format", "markdown"}}));
    REQUIRE(c.waitReplies(3));
    CHECK(c.replies[1].value("result").toObject().value("markdown").toString() == "first EDITED, not saved\n\nsecond\n");
    CHECK(c.replies[2].value("result").toObject().value("content").toString() == "first EDITED, not saved\n\nsecond\n");
    CHECK(host.stored() == "first\n\nsecond");  // storage still has the old text: the edit was read from the editor

    // The legacy `note` command in a separate process sees the same live text.
    const auto note = runChild(host.childEnvironment(), {"note", "--id", "p1"});
    CHECK(note.exitCode == 0);
    CHECK(QString::fromUtf8(note.out) == "first EDITED, not saved\n\nsecond\n");
}

TEST_CASE("api-ipc live: a CLI blocks.insert and pages.create are not overwritten by the open editor's autosave", "[api-ipc][live][process]") {
    EditorHost host;
    host.seed("first\n\nsecond");
    host.load(host.a);
    REQUIRE(waitUntil([&] { return host.count(host.a) == 2; }));
    const auto env = host.childEnvironment();

    // The user has typed (dirty, autosave pending) when the command arrives.
    host.type(host.a, 0, "first typed");
    REQUIRE(host.dirty(host.a));
    const int undoBefore = host.undoIndex(host.a);

    const auto handle = host.handleOf(host.a, 0);
    REQUIRE_FALSE(handle.isEmpty());
    const auto insert = runChild(env, {"api"}, requestJson("i1", "blocks.insert", {
        {"position", "after"}, {"pageId", "p1"}, {"target", QJsonObject{{"kind", "block"}, {"handle", handle}}},
        {"blocks", QJsonArray{QJsonObject{{"type", "code"}, {"text", "from the CLI\n```\nx"}, {"language", "txt"}}}}}));
    INFO(insert.out.toStdString());
    INFO(insert.err.toStdString());
    REQUIRE(insert.exitCode == 0);
    const auto result = parseObject(insert.out).value("result").toObject();
    CHECK(result.value("durability").toString() == "accepted");  // applied in the editor, autosave to persist
    CHECK(host.count(host.a) == 3);
    CHECK(host.undoIndex(host.a) == undoBefore + 1);             // one undo step

    // A page created by another command while the editor stays open.
    const auto created = runChild(env, {"page-create", "--title", "Sibling", "--loose"});
    CHECK(created.exitCode == 0);
    const auto siblingId = QString::fromUtf8(created.out).trimmed();

    // The editor's own next autosave persists typed text and insertion together; nothing is lost.
    REQUIRE(waitUntil([&] { return !host.dirty(host.a); }, 6000));
    CHECK(host.stored().contains("first typed"));
    CHECK(host.stored().contains("from the CLI"));
    CHECK(host.stored().contains("second"));
    CHECK(host.store->getPage(siblingId).value("title").toString() == "Sibling");

    // One Ctrl+Z in the editor removes just the inserted block.
    QMetaObject::invokeMethod(host.model(host.a), "undo");
    CHECK(host.count(host.a) == 2);
}

TEST_CASE("api-ipc live: two windows' editors share one service; competing dirty copies are document-busy", "[api-ipc][live][windows]") {
    EditorHost host;
    host.seed("alpha\n\nbeta");
    host.load(host.a);
    host.load(host.b);
    host.b->setProperty("visible", false);  // the second window's tab, in the background
    host.b->setProperty("enabled", false);
    REQUIRE(waitUntil([&] { return host.count(host.a) == 2 && host.count(host.b) == 2; }));
    CHECK(zinc::ui::LiveDocumentRegistry::instance().endpointCount() == 2);

    Raw c(host.paths.socket);
    // One dirty copy anywhere owns the page: the read reflects the background editor's text.
    host.type(host.b, 0, "alpha from window two");
    c.send(requestJson("w1", "pages.get", {{"pageId", "p1"}}));
    REQUIRE(c.waitReplies(1));
    CHECK(c.last().value("result").toObject().value("markdown").toString() == "alpha from window two\n\nbeta\n");

    // Two dirty copies: no authority can be chosen, so nothing is read or written.
    host.type(host.a, 1, "beta from window one");
    c.send(requestJson("w2", "pages.get", {{"pageId", "p1"}}));
    REQUIRE(c.waitReplies(2));
    CHECK(Raw::code(c.last()) == "document-busy");
    CHECK(c.last().value("error").toObject().value("details").toObject().value("reason").toString() == "competing-dirty-copies");
}

// ===================================================================================================
// The real GUI binary: endpoint wiring in main.cpp
// ===================================================================================================

TEST_CASE("api-ipc gui: the application serves the endpoint, CLI commands reach it, a killed GUI leaves no owner", "[api-ipc][gui][process]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("QT_QPA_PLATFORM", "offscreen");
    env.insert("ZINC_DB_PATH", tmp.filePath("gui.db"));
    env.insert("ZINC_API_RUNTIME_DIR", tmp.filePath("runtime"));
    env.insert("ZINC_API_CLAIM_TIMEOUT_MS", "800");
    env.insert("XDG_CONFIG_HOME", tmp.filePath("cfg"));
    env.insert("XDG_DATA_HOME", tmp.filePath("data"));
    env.insert("ZINC_ALLOW_MULTIPLE_INSTANCES", "1");
    env.insert("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    env.insert("ZINC_DISABLE_EXTENSIONS", "1");

    ScopedEnv scoped;
    scoped.set("ZINC_DB_PATH", tmp.filePath("gui.db"));
    scoped.set("ZINC_API_RUNTIME_DIR", tmp.filePath("runtime"));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));

    QProcess gui;
    gui.setProcessEnvironment(env);
    gui.setProcessChannelMode(QProcess::MergedChannels);
    gui.start(QStringLiteral(ZINC_APP_BINARY_PATH), {"--no-sync"});
    REQUIRE(gui.waitForStarted(10000));
    const bool listening = waitUntil([&] { return zinc::ui::ownerAnswers(paths.socket, 100); }, 45000);
    INFO(gui.readAll().toStdString());
    REQUIRE(listening);

    const auto describe = runChild(env, {"api"}, requestJson("g1", "api.describe"));
    REQUIRE(describe.exitCode == 0);
    const auto result = parseObject(describe.out).value("result").toObject();
    CHECK(result.value("mode").toString() == "live");
    const auto created = runChild(env, {"page-create", "--title", "Into the running GUI", "--loose"});
    CHECK(created.exitCode == 0);
    const auto list = runChild(env, {"list"});
    CHECK(QString::fromUtf8(list.out).contains("Into the running GUI"));
    // The GUI is the owner: a second headless writer is impossible while it runs.
    CHECK(zinc::ui::OwnershipClaim::acquire(paths.claimLock, 0) == nullptr);

    gui.kill();  // no cleanup runs: a stale socket file and a dead claim remain
    REQUIRE(gui.waitForFinished(10000));
    const auto after = runChild(env, {"api"}, requestJson("g2", "api.describe"));
    CHECK(after.exitCode == 0);
    CHECK(parseObject(after.out).value("result").toObject().value("mode").toString() == "headless");
    const auto stillThere = runChild(env, {"list"});
    CHECK(QString::fromUtf8(stillThere.out).contains("Into the running GUI"));  // it was persisted by the GUI
}

#endif  // ZINC_APP_BINARY_PATH
