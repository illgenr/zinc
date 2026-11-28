// Language services (docs/language-service-protocol.md, plan/language-providers.md milestone 5):
// the manifest contribution, the codec, and the process lifecycle through the Python reference
// service in tests/extensions/fixtures/packages/fake-service. Needs python3 on PATH; the process
// tests are skipped without it.

#include "extensions/LanguageServiceManager.hpp"
#include "extensions/LanguageServiceProtocol.hpp"
#include "extensions/LanguageServices.hpp"
#include "extensions/PackageTrust.hpp"
#include "fixtures.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <memory>

#if !defined(Q_OS_WIN)
#include <csignal>
#include <sys/types.h>
#endif

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

// ---- Manifest helpers ----------------------------------------------------------------------------

QJsonObject launchSpec(const QString& command, const QJsonArray& args = {}) {
    return QJsonObject{{"command", command}, {"args", args}};
}

QJsonObject serviceJson(const QString& id = "scheme-lsp") {
    return QJsonObject{{"id", id},
                       {"label", "Scheme LSP"},
                       {"description", "scheme-lsp-server"},
                       {"fences", QJsonArray{"zinc-repl-gambit"}},
                       {"protocol", 1},
                       {"entry", QJsonObject{{"linux", launchSpec("python3", {"-B", "-u", "bridge/zinc_bridge.py"})},
                                             {"macos", launchSpec("python3", {"-B", "-u", "bridge/zinc_bridge.py"})},
                                             {"windows", launchSpec("python.exe", {"-B", "-u", "bridge/zinc_bridge.py"})}}}};
}

QJsonObject servicePackage(const QJsonArray& services) {
    return QJsonObject{{"id", "org.example.lsp"},
                       {"name", "LSP"},
                       {"version", "0.1.0"},
                       {"apiVersion", 2},
                       {"contributes", QJsonObject{{"languageServices", services}}}};
}

ManifestIssues issuesOf(const QJsonObject& manifest) {
    const auto parsed = parseManifest(QJsonDocument(manifest).toJson());
    REQUIRE(parsed.is_err());
    return parsed.unwrap_err();
}

bool hasIssue(const ManifestIssues& issues, const QString& code, const QString& path) {
    return std::any_of(issues.cbegin(), issues.cend(),
                       [&](const ManifestIssue& i) { return i.code == code && i.path == path; });
}

QJsonObject withField(const QString& key, const QJsonValue& value) {
    QJsonObject service = serviceJson();
    service[key] = value;
    return servicePackage(QJsonArray{service});
}

}  // namespace

// ---- Manifest ----------------------------------------------------------------------------------

TEST_CASE("a service-only v2 package is valid", "[language-service][manifest]") {
    const auto parsed = parseManifest(QJsonDocument(servicePackage(QJsonArray{serviceJson()})).toJson());
    REQUIRE(parsed.is_ok());
    const Manifest& m = parsed.unwrap();
    REQUIRE(m.contributes.languageServices.size() == 1);
    const LanguageServiceContribution& s = m.contributes.languageServices.front();
    CHECK(s.id == "scheme-lsp");
    CHECK(s.label == "Scheme LSP");
    CHECK(s.fences == QStringList{"zinc-repl-gambit"});
    CHECK(s.protocol == 1);
    CHECK(s.entry.value("linux").command == "python3");
    CHECK(s.entry.value("linux").args == QStringList{"-B", "-u", "bridge/zinc_bridge.py"});
    CHECK_FALSE(m.contributes.empty());
}

TEST_CASE("the fake-service fixture is a valid package", "[language-service][manifest]") {
    const auto parsed = parseManifest(readFixture("packages/fake-service/manifest.json"));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap().contributes.languageServices.front().fences
          == QStringList{"zinc-repl-gambit", "zinc-repl"});
}

TEST_CASE("v1 manifests cannot contribute language services", "[language-service][manifest]") {
    QJsonObject m = servicePackage(QJsonArray{serviceJson()});
    m["apiVersion"] = 1;
    m["entry"] = "main.scm";
    m["commands"] = QJsonArray{QJsonObject{{"id", "x"}, {"title", "X"}, {"capabilities", QJsonArray{"selection.read"}}}};
    CHECK(hasIssue(issuesOf(m), "unknown-field", "$.contributes.languageServices"));
}

TEST_CASE("a service may sit beside repls and commands", "[language-service][manifest]") {
    QJsonObject m = servicePackage(QJsonArray{serviceJson()});
    QJsonObject contributes = m["contributes"].toObject();
    contributes["repls"] = QJsonArray{QJsonObject{{"id", "python"}, {"label", "Python"}, {"protocol", 1},
                                                  {"entry", QJsonObject{{"linux", launchSpec("python3", {"adapter.py"})}}}}};
    m["contributes"] = contributes;
    CHECK(parseManifest(QJsonDocument(m).toJson()).is_ok());
}

TEST_CASE("service ids share the namespace of repl ids and are validated like them", "[language-service][manifest]") {
    QJsonObject m = servicePackage(QJsonArray{serviceJson("python")});
    QJsonObject contributes = m["contributes"].toObject();
    contributes["repls"] = QJsonArray{QJsonObject{{"id", "python"}, {"label", "Python"}, {"protocol", 1},
                                                  {"entry", QJsonObject{{"linux", launchSpec("python3", {"adapter.py"})}}}}};
    m["contributes"] = contributes;
    CHECK(hasIssue(issuesOf(m), "duplicate-id", "$.contributes.languageServices[0].id"));

    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{serviceJson("biwa")})), "reserved-id",
                   "$.contributes.languageServices[0].id"));
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{serviceJson("gambit")})), "reserved-id",
                   "$.contributes.languageServices[0].id"));
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{serviceJson("Bad Id")})), "invalid-id",
                   "$.contributes.languageServices[0].id"));
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{serviceJson("a"), serviceJson("a")})), "duplicate-id",
                   "$.contributes.languageServices[1].id"));
}

TEST_CASE("at most two services per package", "[language-service][manifest]") {
    CHECK(parseManifest(QJsonDocument(servicePackage(QJsonArray{serviceJson("a"), serviceJson("b")})).toJson()).is_ok());
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{serviceJson("a"), serviceJson("b"), serviceJson("c")})),
                   "too-many", "$.contributes.languageServices"));
}

TEST_CASE("service fences are REPL fences", "[language-service][manifest]") {
    const QString at = "$.contributes.languageServices[0].fences";
    for (const char* ok : {"zinc-repl", "zinc-repl-gambit", "zinc-repl:org.example.python/python",
                           "zinc-repl:org.later.installed/not-yet"}) {
        INFO(ok);
        CHECK(parseManifest(QJsonDocument(withField("fences", QJsonArray{ok})).toJson()).is_ok());
    }
    for (const char* bad : {"python", "zinc-repl-other", "zinc-repl:", "zinc-repl:nopackage", "zinc-repl:a/b/c",
                            "zinc-repl:Org.Example/Python", "zinc-repl:org.example/py thon", "", "```zinc-repl"}) {
        INFO(bad);
        CHECK(hasIssue(issuesOf(withField("fences", QJsonArray{bad})), "invalid-fence", at + "[0]"));
    }
    CHECK(hasIssue(issuesOf(withField("fences", QJsonArray{})), "empty-field", at));
    CHECK(hasIssue(issuesOf(withField("fences", "zinc-repl")), "wrong-type", at));
    CHECK(hasIssue(issuesOf(withField("fences", QJsonArray{"zinc-repl", "zinc-repl"})), "duplicate-fence", at + "[1]"));
    QJsonArray nine;
    for (int i = 0; i < 9; ++i) nine.append(QString("zinc-repl:org.example/p%1").arg(i));
    CHECK(hasIssue(issuesOf(withField("fences", nine)), "too-many", at));
    QJsonArray eight;
    for (int i = 0; i < 8; ++i) eight.append(QString("zinc-repl:org.example/p%1").arg(i));
    CHECK(parseManifest(QJsonDocument(withField("fences", eight)).toJson()).is_ok());
}

TEST_CASE("service fields are required and typed like a repl's", "[language-service][manifest]") {
    const QString at = "$.contributes.languageServices[0]";
    QJsonObject noLabel = serviceJson();
    noLabel.remove("label");
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{noLabel})), "missing-field", at + ".label"));
    QJsonObject noFences = serviceJson();
    noFences.remove("fences");
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{noFences})), "missing-field", at + ".fences"));
    QJsonObject noProtocol = serviceJson();
    noProtocol.remove("protocol");
    CHECK(hasIssue(issuesOf(servicePackage(QJsonArray{noProtocol})), "missing-field", at + ".protocol"));
    CHECK(hasIssue(issuesOf(withField("protocol", 2)), "unsupported-protocol", at + ".protocol"));
    CHECK(hasIssue(issuesOf(withField("entry", QJsonObject{})), "empty-field", at + ".entry"));
    CHECK(hasIssue(issuesOf(withField("surprise", 1)), "unknown-field", at + ".surprise"));
    CHECK(hasIssue(issuesOf(withField("language", "scheme")), "unknown-field", at + ".language"));
    CHECK(hasIssue(issuesOf(withField("entry", QJsonObject{{"linux", launchSpec("../escape")}})), "invalid-command",
                   at + ".entry.linux.command"));
    CHECK(hasIssue(issuesOf(withField("entry", QJsonObject{{"linux", launchSpec("python3", {"; rm -rf"})}})),
                   "invalid-arg", at + ".entry.linux.args[0]"));
}

TEST_CASE("a v2 manifest with nothing to run is still refused", "[language-service][manifest]") {
    QJsonObject m = servicePackage(QJsonArray{});
    CHECK(hasIssue(issuesOf(m), "nothing-to-run", "$"));
}

// ---- Descriptors, trust and environment ------------------------------------------------------------

TEST_CASE("service descriptors, trust keys and environment", "[language-service]") {
    const auto parsed = parseManifest(QJsonDocument(servicePackage(QJsonArray{serviceJson()})).toJson());
    REQUIRE(parsed.is_ok());
    const auto defs = languageServicesOf(parsed.unwrap(), "/pkg", "linux");
    REQUIRE(defs.size() == 1);
    CHECK(defs.front().key() == "org.example.lsp/scheme-lsp");
    REQUIRE(defs.front().launch.has_value());
    CHECK(defs.front().launch->command == "python3");
    CHECK_FALSE(languageServicesOf(parsed.unwrap(), "/pkg", "plan9").front().launch.has_value());
    CHECK(serviceRecordId("scheme-lsp") == "service:scheme-lsp");

    const ResolvedLaunch a{"/usr/bin/python3", {"-B"}, "/pkg"};
    const ResolvedLaunch b{"/opt/python3", {"-B"}, "/pkg"};
    const QString key = serviceTrustKey(defs.front(), "hash", a);
    CHECK(key == trustKey("org.example.lsp", "hash", LaunchIdentity{"service:scheme-lsp", "python3",
                                                                     {"-B", "-u", "bridge/zinc_bridge.py"}, "/usr/bin/python3"}));
    CHECK(key != serviceTrustKey(defs.front(), "hash", b));       // another interpreter
    CHECK(key != serviceTrustKey(defs.front(), "other", a));      // other files
    LanguageServiceDef renamed = defs.front();
    renamed.serviceId = "other";
    CHECK(key != serviceTrustKey(renamed, "hash", a));            // another service
    CHECK(key != trustKey("org.example.lsp", "hash", LaunchIdentity{"scheme-lsp", "python3",
                                                                     {"-B", "-u", "bridge/zinc_bridge.py"}, "/usr/bin/python3"}));

    QProcessEnvironment base;
    base.insert("ZINC_GAMBIT_GSI", "stale");
    base.insert("KEEP", "1");
    const auto env = serviceProcessEnvironment(base, ServiceEnvironment{"", "/g", "/state"});
    CHECK_FALSE(env.contains("ZINC_GAMBIT_GSI"));
    CHECK(env.value("ZINC_GAMBIT_DIR") == "/g");
    CHECK(env.value("ZINC_SERVICE_STATE_DIR") == "/state");
    CHECK(env.value("ZINC_SERVICE_PROTOCOL") == "1");
    CHECK(env.value("KEEP") == "1");
}

// ---- Codec ----------------------------------------------------------------------------------------

TEST_CASE("service hello is validated", "[language-service][codec]") {
    ServiceHello hello;
    hello.service = "scheme-lsp";
    hello.operations = {"complete", "hover"};
    hello.maxCodeBytes = 262144;
    hello.adapter = "zinc-gambit-lsp 0.1.0";
    const auto parsed = parseServiceHello(serializeServiceHello(hello), "scheme-lsp");
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == hello);
    CHECK(parsed.unwrap().offers(AssistKind::Hover));

    const auto parse = [](const QJsonObject& o, const QString& expected = "scheme-lsp") {
        return parseServiceHello(QJsonDocument(o).toJson(), expected);
    };
    const QJsonObject good{{"op", "hello"}, {"protocol", 1}, {"service", "scheme-lsp"},
                           {"operations", QJsonArray{"complete"}}};
    REQUIRE(parse(good).is_ok());
    CHECK(parse(good, "other").is_err());  // wrong service
    QJsonObject v2 = good;
    v2["protocol"] = 2;
    REQUIRE(parse(v2).is_err());
    CHECK(parse(v2).unwrap_err().code == "unsupported-protocol");
    QJsonObject unknown = good;
    unknown["surprise"] = 1;
    CHECK(parse(unknown).is_err());
    QJsonObject noOps = good;
    noOps["operations"] = QJsonArray{"eval", "rename"};
    CHECK(parse(noOps).is_err());  // unknown names are ignored, none left
    QJsonObject mixed = good;
    mixed["operations"] = QJsonArray{"rename", "hover", "hover"};
    REQUIRE(parse(mixed).is_ok());
    CHECK(parse(mixed).unwrap().operations == QStringList{"hover"});
    QJsonObject badLimit = good;
    badLimit["limits"] = QJsonObject{{"maxCodeBytes", 0}};
    CHECK(parse(badLimit).is_err());
    CHECK(parseServiceHello("not json", "").is_err());
    QJsonObject notHello = good;
    notHello["op"] = "completions";
    CHECK(parse(notHello).is_err());
}

TEST_CASE("service queries, close and shutdown frames", "[language-service][codec]") {
    ServiceQuery q;
    q.id = 12;
    q.kind = AssistKind::Complete;
    q.doc = "d3f1a9";
    q.fence = "zinc-repl-gambit";
    q.code = "(define (sq x) (* x x))\n(sq";
    q.cursor = 28;
    const QByteArray wire = serializeServiceQuery(q);
    const QJsonObject o = QJsonDocument::fromJson(wire).object();
    CHECK(o["op"] == "complete");
    CHECK(o["id"] == 12);
    CHECK(o["doc"] == "d3f1a9");
    CHECK(o["fence"] == "zinc-repl-gambit");
    CHECK(o["cursor"] == 28);
    REQUIRE(parseServiceQuery(wire).is_ok());
    CHECK(parseServiceQuery(wire).unwrap() == q);
    q.kind = AssistKind::Hover;
    CHECK(QJsonDocument::fromJson(serializeServiceQuery(q)).object()["op"] == "hover");

    CHECK(QJsonDocument::fromJson(serializeServiceClose("d3f1a9")).object()
          == QJsonObject{{"op", "close"}, {"doc", "d3f1a9"}});
    CHECK(QJsonDocument::fromJson(serializeServiceShutdown()).object() == QJsonObject{{"op", "shutdown"}});
}

TEST_CASE("doc ids are stable, distinct and valid", "[language-service][codec]") {
    const QString a = serviceDocId("tab1|page1", "block-1");
    CHECK(a == serviceDocId("tab1|page1", "block-1"));
    CHECK(a != serviceDocId("tab1|page1", "block-2"));
    CHECK(a != serviceDocId("tab2|page1", "block-1"));
    CHECK(a.size() == 32);
    CHECK(isValidServiceDocId(a));
    CHECK_FALSE(a.contains("tab1"));
    CHECK_FALSE(isValidServiceDocId(""));
    CHECK_FALSE(isValidServiceDocId("has space"));
    CHECK_FALSE(isValidServiceDocId(QString(65, 'a')));
    CHECK(isValidServiceDocId(QString(64, 'a')));
    // "a|bc" vs "ab|c": the separator keeps them apart.
    CHECK(serviceDocId("a", "bc") != serviceDocId("ab", "c"));
}

TEST_CASE("provider ids map to fences", "[language-service][codec]") {
    CHECK(fenceOfProviderId("biwa") == "zinc-repl");
    CHECK(fenceOfProviderId("gambit") == "zinc-repl-gambit");
    CHECK(fenceOfProviderId("org.example.python/python") == "zinc-repl:org.example.python/python");
}

TEST_CASE("service replies are the assist replies", "[language-service][codec]") {
    const auto ok = parseServiceReply(R"({"op":"completions","id":12,"items":[{"label":"sq"}]})");
    REQUIRE(ok.is_ok());
    CHECK(ok.unwrap().wire.id == 12);
    CHECK(parseServiceReply(R"({"op":"completions","id":12,"items":[],"extra":1})").is_err());
    CHECK(parseServiceReply(R"({"op":"completions","id":12,"items":"x"})").is_err());
    CHECK(parseServiceReply(R"({"op":"hover","id":1,"error":{"message":"no"}})").unwrap().error.has_value());
    CHECK(serviceFrameId(R"({"op":"completions","id":7,"items":"bad"})") == std::optional<quint64>(7));
    CHECK_FALSE(serviceFrameId("[1]").has_value());
    CHECK(isNotJsonObject("nope"));
    CHECK_FALSE(isNotJsonObject("{}"));
}

// ---- Lifecycle ------------------------------------------------------------------------------------

namespace {

bool processGone(qint64 pid) {
#if defined(Q_OS_WIN)
    Q_UNUSED(pid);
    return true;
#else
    return ::kill(static_cast<pid_t>(pid), 0) != 0;
#endif
}

void killProcess(qint64 pid) {
#if !defined(Q_OS_WIN)
    ::kill(static_cast<pid_t>(pid), SIGKILL);
#else
    Q_UNUSED(pid);
#endif
}

QString python() {
    return QStandardPaths::findExecutable(QStringLiteral("python3"));
}

#define REQUIRE_PYTHON() \
    do { if (python().isEmpty()) { SKIP("python3 is not on PATH"); } } while (false)

template <typename Pred>
bool waitUntil(Pred done, int maxMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < maxMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

bool copyTree(const QString& from, const QString& to) {
    QDir().mkpath(to);
    const QDir src(from);
    for (const QFileInfo& e : src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString target = to + "/" + e.fileName();
        if (e.isDir() ? !copyTree(e.filePath(), target) : !QFile::copy(e.filePath(), target)) {
            return false;
        }
    }
    return true;
}

struct EnvVar {
    EnvVar(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
    ~EnvVar() { qunsetenv(name_); }
    const char* name_;
};

// A package folder with the fake service, a manager over a catalog the test can change, and the
// helpers to ask it questions.
struct Rig {
    QTemporaryDir root;
    QString pkg;
    QString state;
    bool trusted = true;
    bool allowed = true;
    QString key = "key-1";
    int freshCalls = 0;
    std::unique_ptr<LanguageServiceManager> manager;

    explicit Rig(const ServiceTimings& timings = {}, const QStringList& fences = {"zinc-repl-gambit", "zinc-repl"}) {
        REQUIRE(root.isValid());
        pkg = root.filePath("pkg");
        state = root.filePath("state");
        REQUIRE(copyTree(fixturePath("packages/fake-service"), pkg));
        ServiceCatalog catalog;
        catalog.stateRoot = state;
        catalog.allowed = [this] { return allowed; };
        catalog.environment = [] { return ServiceEnvironment{"/zinc/gambit/bin/gsi", "/zinc/gambit", {}}; };
        catalog.candidates = [this, fences](bool fresh) {
            if (fresh) ++freshCalls;
            ServiceCandidate c;
            c.def.packageId = "org.example.fake-service";
            c.def.serviceId = "fake";
            c.def.label = "Fake service";
            c.def.fences = fences;
            c.def.packageDir = pkg;
            c.def.launch = ReplLaunchSpec{"python3", {"-u", "service.py"}};
            c.launch = ResolvedLaunch{python(), {"-u", pkg + "/service.py"}, pkg};
            c.trust = trusted ? TrustState::Trusted : TrustState::Untrusted;
            c.trustKey = key;
            return QVector<ServiceCandidate>{c};
        };
        manager = std::make_unique<LanguageServiceManager>(std::move(catalog));
        manager->setTimings(timings);
    }

    QString stateDir() const { return state + "/org.example.fake-service/fake"; }

    AssistRequest request(const QString& code, int cursor, const QString& block = "b1",
                          const QString& provider = "gambit", const QString& owner = "tab|page") const {
        AssistRequest r;
        r.ticket.ownerKey = owner;
        r.ticket.blockId = block;
        r.ticket.documentRevision = 1;
        r.ticket.cursor = cursor;
        r.providerId = provider;
        r.language = "scheme";
        r.text = code;
        r.cursor = cursor;
        r.explicitRequest = true;
        return r;
    }

    // Asks and waits; nullopt when no answer arrives in time.
    std::optional<AssistResult> ask(const AssistRequest& r, AssistKind kind = AssistKind::Complete, int ms = 15000) {
        std::optional<AssistResult> result;
        manager->query(r, kind, [&](AssistResult a) { result = std::move(a); });
        waitUntil([&] { return result.has_value(); }, ms);
        return result;
    }

    QJsonObject envJson() const {
        QFile f(stateDir() + "/env.json");
        REQUIRE(f.open(QIODevice::ReadOnly));
        return QJsonDocument::fromJson(f.readAll()).object();
    }
    QList<QJsonObject> log() const {
        QList<QJsonObject> out;
        QFile f(stateDir() + "/log.jsonl");
        if (f.open(QIODevice::ReadOnly)) {
            for (const QByteArray& line : f.readAll().split('\n')) {
                if (!line.trimmed().isEmpty()) out.append(QJsonDocument::fromJson(line).object());
            }
        }
        return out;
    }
    int logged(const QString& op) const {
        int n = 0;
        for (const auto& e : log()) n += e["op"].toString() == op ? 1 : 0;
        return n;
    }
    int starts() const {
        QFile f(stateDir() + "/starts.txt");
        return f.open(QIODevice::ReadOnly) ? f.readAll().count("start") : 0;
    }
};

QStringList labelsOf(const AssistResult& r) {
    QStringList out;
    for (const auto& i : r.items) out << i.label;
    return out;
}

ServiceTimings fast() {
    ServiceTimings t;
    t.helloMs = 800;
    t.queryMs = 1500;
    t.idleMs = 600000;
    t.shutdownGraceMs = 300;
    return t;
}

}  // namespace

TEST_CASE("a service starts lazily on the first query and never before", "[language-service][lifecycle]") {
    REQUIRE_PYTHON();
    Rig rig;
    // Everything short of a query starts nothing: handles, status, reconcile, closing docs.
    CHECK(rig.manager->handles(rig.request("(foo", 4)));
    CHECK_FALSE(rig.manager->handles(rig.request("(foo", 4, "b1", "python-ish/none")));
    rig.manager->reconcile();
    rig.manager->closeDoc("tab|page", "b1");
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "stopped");
    CHECK(rig.manager->aliveCount() == 0);
    CHECK_FALSE(QFileInfo::exists(rig.state));
    CHECK(rig.freshCalls == 0);

    const auto answer = rig.ask(rig.request("(define x 1)\n(de", 16));
    REQUIRE(answer);
    CHECK(answer->available);
    CHECK(answer->priority == kAssistPriorityService);
    CHECK(labelsOf(*answer) == QStringList{"svc-define", "svc-echo"});  // sorted by label
    CHECK(answer->items.first().documentation == "from the fake service");
    CHECK(rig.manager->aliveCount() == 1);
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "running");
    CHECK(rig.freshCalls == 1);  // trust re-checked against the files as they are at launch
    CHECK(rig.starts() == 1);

    // Same process for the next query and for a Biwa cell (the fixture lists both fences).
    const auto second = rig.ask(rig.request("(map f l)", 4, "b2", "biwa"));
    REQUIRE(second);
    CHECK(second->available);
    CHECK(rig.starts() == 1);
}

TEST_CASE("a service gets its working directory and environment", "[language-service][lifecycle]") {
    REQUIRE_PYTHON();
    Rig rig;
    REQUIRE(rig.ask(rig.request("(a", 2)));
    const QJsonObject env = rig.envJson();
    CHECK(QDir::cleanPath(env["cwd"].toString()) == QFileInfo(rig.pkg).canonicalFilePath());
    CHECK(env["gsi"] == "/zinc/gambit/bin/gsi");
    CHECK(env["gambitDir"] == "/zinc/gambit");
    CHECK(env["protocol"] == "1");
    CHECK(env["stateDir"].toString() == QFileInfo(rig.stateDir()).absoluteFilePath());
    CHECK_FALSE(QFileInfo(env["stateDir"].toString()).absoluteFilePath().startsWith(QFileInfo(rig.pkg).absoluteFilePath()));
    CHECK(QFileInfo(env["stateDir"].toString()).isWritable());
}

TEST_CASE("writing to the state folder does not change the package's trust hash", "[language-service][lifecycle][trust]") {
    REQUIRE_PYTHON();
    Rig rig;
    const auto before = packageContentHash(rig.pkg);
    REQUIRE(before.is_ok());
    REQUIRE(rig.ask(rig.request("(a", 2)));
    REQUIRE(QFileInfo(rig.stateDir() + "/scratch.bin").isFile());  // the service did write
    const auto after = packageContentHash(rig.pkg);
    REQUIRE(after.is_ok());
    CHECK(after.unwrap() == before.unwrap());
}

TEST_CASE("documents are isolated per cell and hover works", "[language-service][lifecycle]") {
    REQUIRE_PYTHON();
    Rig rig;
    const auto a = rig.ask(rig.request("(alpha", 6, "cell-a"));
    const auto b = rig.ask(rig.request("(beta", 5, "cell-b"));
    REQUIRE(a);
    REQUIRE(b);
    CHECK(labelsOf(*a).contains("svc-alpha"));
    CHECK(labelsOf(*b).contains("svc-beta"));
    CHECK_FALSE(labelsOf(*b).contains("svc-alpha"));
    // The service saw two different doc ids, derived from owner and block.
    QStringList docs;
    for (const auto& e : rig.log()) docs << e["doc"].toString();
    CHECK(docs.contains(serviceDocId("tab|page", "cell-a")));
    CHECK(docs.contains(serviceDocId("tab|page", "cell-b")));
    CHECK(serviceDocId("tab|page", "cell-a") != serviceDocId("tab|page", "cell-b"));
    // The fence is derived from the provider.
    CHECK(rig.log().first()["fence"] == "zinc-repl-gambit");

    const auto hover = rig.ask(rig.request("(map f l)", 2, "cell-a"), AssistKind::Hover);
    REQUIRE(hover);
    REQUIRE(hover->hover.has_value());
    CHECK(hover->hover->contents == "fake hover: map");
    CHECK(hover->hover->rangeStart == 1);
    CHECK(hover->hover->rangeEnd == 4);
}

TEST_CASE("closing a cell sends close for its doc, only to services that know it", "[language-service][lifecycle]") {
    REQUIRE_PYTHON();
    Rig rig;
    rig.manager->closeDoc("tab|page", "never-asked");  // nothing running: nothing happens
    REQUIRE(rig.ask(rig.request("(a", 2, "cell-a")));
    rig.manager->closeDoc("tab|page", "unknown-cell");
    rig.manager->closeDoc("tab|page", "cell-a");
    REQUIRE(waitUntil([&] { return rig.logged("close") == 1; }, 5000));
    CHECK(rig.log().last()["doc"] == serviceDocId("tab|page", "cell-a"));
    rig.manager->closeDoc("tab|page", "cell-a");  // already closed
    QCoreApplication::processEvents();
    CHECK(rig.logged("close") == 1);
}

TEST_CASE("a newer query for a doc replaces the older; at most four overall", "[language-service][lifecycle][inflight]") {
    REQUIRE_PYTHON();
    EnvVar mode("ZINC_FAKE_SERVICE_MODE", "delay");
    EnvVar delay("ZINC_FAKE_SERVICE_DELAY_MS", "400");
    ServiceTimings t = fast();
    t.queryMs = 5000;  // the service answers one query at a time, 400 ms each
    Rig rig(t);

    std::optional<AssistResult> first, second;
    rig.manager->query(rig.request("(one", 4, "same"), AssistKind::Complete, [&](AssistResult r) { first = r; });
    rig.manager->query(rig.request("(two", 4, "same"), AssistKind::Complete, [&](AssistResult r) { second = r; });
    REQUIRE(first.has_value());  // replaced at once, before the service answered anything
    CHECK_FALSE(first->available);
    REQUIRE(waitUntil([&] { return second.has_value(); }, 10000));
    CHECK(second->available);
    CHECK(labelsOf(*second).contains("svc-two"));
    // The replaced query's late reply is ignored: the process lives and nothing was counted.
    waitUntil([] { return false; }, 700);
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "running");
    CHECK(rig.manager->aliveCount() == 1);

    // Five different docs: the fifth is refused at once, the other four are answered.
    std::optional<AssistResult> r[5];
    for (int i = 0; i < 5; ++i) {
        rig.manager->query(rig.request(QString("(w%1").arg(i), 3, QString("doc%1").arg(i)), AssistKind::Complete,
                           [&r, i](AssistResult a) { r[i] = a; });
    }
    REQUIRE(r[4].has_value());
    CHECK_FALSE(r[4]->available);
    REQUIRE(waitUntil([&] { return r[0] && r[1] && r[2] && r[3]; }, 10000));
    for (int i = 0; i < 4; ++i) {
        CHECK(r[i]->available);
        CHECK(labelsOf(*r[i]).contains(QString("svc-w%1").arg(i)));
    }
}

TEST_CASE("an unanswered query is dropped after the timeout and its late reply is ignored", "[language-service][lifecycle]") {
    REQUIRE_PYTHON();
    EnvVar mode("ZINC_FAKE_SERVICE_MODE", "late-reply");
    EnvVar delay("ZINC_FAKE_SERVICE_DELAY_MS", "900");
    ServiceTimings t = fast();
    t.queryMs = 250;
    Rig rig(t);
    QElapsedTimer timer;
    timer.start();
    const auto answer = rig.ask(rig.request("(late", 5));
    REQUIRE(answer);
    CHECK_FALSE(answer->available);
    CHECK(timer.elapsed() < 800);
    waitUntil([] { return false; }, 1200);  // the late reply arrives meanwhile
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "running");
    CHECK(rig.starts() == 1);
    CHECK(rig.manager->status("org.example.fake-service", "fake").error.isEmpty());
}

TEST_CASE("a malformed reply is dropped; five in a row end the process", "[language-service][lifecycle][malformed]") {
    REQUIRE_PYTHON();
    SECTION("one bad reply costs only that query") {
        EnvVar mode("ZINC_FAKE_SERVICE_MODE", "malformed-once");
        Rig rig(fast());
        const auto bad = rig.ask(rig.request("(x", 2, "a"));
        REQUIRE(bad);
        CHECK_FALSE(bad->available);
        const auto good = rig.ask(rig.request("(y", 2, "a"));
        REQUIRE(good);
        CHECK(good->available);
        CHECK(rig.starts() == 1);
    }
    SECTION("five in a row kill it") {
        EnvVar mode("ZINC_FAKE_SERVICE_MODE", "malformed");
        Rig rig(fast());
        for (int i = 0; i < 4; ++i) {
            const auto bad = rig.ask(rig.request("(x", 2, QString("c%1").arg(i)));
            REQUIRE(bad);
            CHECK_FALSE(bad->available);
            CHECK(rig.manager->status("org.example.fake-service", "fake").state == "running");
        }
        const auto last = rig.ask(rig.request("(x", 2, "c4"));
        REQUIRE(last);
        CHECK_FALSE(last->available);
        CHECK(waitUntil([&] { return rig.manager->aliveCount() == 0; }, 5000));
        CHECK(rig.manager->status("org.example.fake-service", "fake").error.contains("malformed"));
    }
}

TEST_CASE("a non-JSON frame, an oversized frame or a wrong hello is a crash", "[language-service][lifecycle]") {
    REQUIRE_PYTHON();
    for (const char* mode : {"non-json", "huge-frame", "garbage-hello", "wrong-service", "wrong-protocol"}) {
        INFO(mode);
        EnvVar m("ZINC_FAKE_SERVICE_MODE", mode);
        Rig rig(fast());
        const auto answer = rig.ask(rig.request("(x", 2));
        REQUIRE(answer);
        CHECK_FALSE(answer->available);
        CHECK(waitUntil([&] { return rig.manager->aliveCount() == 0; }, 5000));
        CHECK_FALSE(rig.manager->status("org.example.fake-service", "fake").error.isEmpty());
    }
}

TEST_CASE("a service that never says hello is killed after the hello timeout", "[language-service][lifecycle][hello]") {
    REQUIRE_PYTHON();
    EnvVar mode("ZINC_FAKE_SERVICE_MODE", "no-hello");
    ServiceTimings t = fast();
    t.helloMs = 300;
    Rig rig(t);
    QElapsedTimer timer;
    timer.start();
    const auto answer = rig.ask(rig.request("(x", 2));
    REQUIRE(answer);
    CHECK_FALSE(answer->available);
    CHECK(timer.elapsed() >= 280);
    CHECK(timer.elapsed() < 3000);
    CHECK(rig.manager->aliveCount() == 0);
    CHECK(rig.manager->status("org.example.fake-service", "fake").error.contains("hello"));
}

TEST_CASE("a crashing service restarts lazily, three starts per window, then it is failed", "[language-service][lifecycle][crash]") {
    REQUIRE_PYTHON();
    EnvVar mode("ZINC_FAKE_SERVICE_MODE", "crash-on-query");
    Rig rig(fast());
    for (int i = 1; i <= 3; ++i) {
        INFO("start " << i);
        const auto answer = rig.ask(rig.request("(x", 2, QString("c%1").arg(i)));
        REQUIRE(answer);
        CHECK_FALSE(answer->available);
        CHECK(rig.starts() == i);
    }
    const ServiceStatus failed = rig.manager->status("org.example.fake-service", "fake");
    CHECK(failed.state == "failed");
    CHECK(failed.stderrTail.contains("boom: service crashed"));
    CHECK(failed.startCount == 3);
    CHECK_FALSE(rig.manager->handles(rig.request("(x", 2)));  // static answers stand alone now
    const auto refused = rig.ask(rig.request("(x", 2, "c9"));
    REQUIRE(refused);
    CHECK_FALSE(refused->available);
    CHECK(rig.starts() == 3);  // never a fourth start

    // The user retries (or the package is reloaded): a clean slate.
    rig.manager->retry("org.example.fake-service", "fake");
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "stopped");
    CHECK(rig.manager->handles(rig.request("(x", 2)));
}

TEST_CASE("a crash after a good answer restarts on the next query", "[language-service][lifecycle][crash]") {
    REQUIRE_PYTHON();
    Rig rig(fast());
    REQUIRE(rig.ask(rig.request("(x", 2))->available);
    qint64 pid = rig.manager->status("org.example.fake-service", "fake").processId;
    REQUIRE(pid > 0);
    killProcess(pid);
    REQUIRE(waitUntil([&] { return rig.manager->aliveCount() == 0; }, 5000));
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "stopped");
    const auto again = rig.ask(rig.request("(y", 2));
    REQUIRE(again);
    CHECK(again->available);
    CHECK(rig.starts() == 2);
}

TEST_CASE("an idle service shuts down and restarts on the next query", "[language-service][lifecycle][idle]") {
    REQUIRE_PYTHON();
    ServiceTimings t = fast();
    t.idleMs = 400;
    Rig rig(t);
    REQUIRE(rig.ask(rig.request("(x", 2))->available);
    CHECK(rig.manager->aliveCount() == 1);
    REQUIRE(waitUntil([&] { return rig.manager->aliveCount() == 0; }, 5000));
    CHECK(rig.manager->status("org.example.fake-service", "fake").state == "stopped");
    CHECK(rig.manager->status("org.example.fake-service", "fake").error.isEmpty());  // not a failure
    REQUIRE(waitUntil([&] { return rig.logged("shutdown") == 1; }, 3000));  // it was asked to shut down
    REQUIRE(rig.ask(rig.request("(y", 2))->available);
    CHECK(rig.starts() == 2);
}

TEST_CASE("shutdown sends the shutdown frame and the process ends", "[language-service][lifecycle][shutdown]") {
    REQUIRE_PYTHON();
    Rig rig(fast());
    REQUIRE(rig.ask(rig.request("(x", 2))->available);
    const qint64 pid = rig.manager->status("org.example.fake-service", "fake").processId;
    rig.manager->shutdownAll();
    CHECK(rig.manager->aliveCount() == 0);
    REQUIRE(waitUntil([&] { return rig.logged("shutdown") == 1; }, 3000));
    REQUIRE(waitUntil([&] { return processGone(pid); }, 5000));  // gone
}

TEST_CASE("a query in flight is answered at once when the service is shut down", "[language-service][lifecycle][shutdown]") {
    REQUIRE_PYTHON();
    EnvVar mode("ZINC_FAKE_SERVICE_MODE", "silent");  // never answers queries
    Rig rig(fast());
    std::optional<AssistResult> pending;
    rig.manager->query(rig.request("(x", 2), AssistKind::Complete, [&](AssistResult r) { pending = r; });
    REQUIRE(waitUntil([&] { return rig.manager->status("org.example.fake-service", "fake").state == "running"; }, 5000));
    const qint64 pid = rig.manager->status("org.example.fake-service", "fake").processId;
    rig.manager->shutdownAll();
    REQUIRE(pending.has_value());  // the query in flight is answered (unavailable) at once
    CHECK_FALSE(pending->available);
    REQUIRE(waitUntil([&] { return processGone(pid); }, 6000));
}

TEST_CASE("trust, enablement and the Settings switch gate every start", "[language-service][lifecycle][gate]") {
    REQUIRE_PYTHON();
    SECTION("untrusted") {
        Rig rig;
        rig.trusted = false;
        rig.manager->reconcile();
        CHECK_FALSE(rig.manager->handles(rig.request("(x", 2)));
        const auto answer = rig.ask(rig.request("(x", 2));
        REQUIRE(answer);
        CHECK_FALSE(answer->available);
        CHECK(rig.manager->aliveCount() == 0);
        CHECK_FALSE(QFileInfo::exists(rig.state));
    }
    SECTION("the switch is off") {
        Rig rig;
        rig.allowed = false;
        CHECK_FALSE(rig.manager->handles(rig.request("(x", 2)));
        const auto answer = rig.ask(rig.request("(x", 2));
        REQUIRE(answer);
        CHECK_FALSE(answer->available);
        CHECK(rig.manager->aliveCount() == 0);
        CHECK_FALSE(QFileInfo::exists(rig.state));
    }
    SECTION("trust that fails the fresh check at launch") {
        Rig rig;
        // The cached view says trusted; the files on disk no longer match the record.
        rig.manager->handles(rig.request("(x", 2));  // fill the cache while trusted
        rig.trusted = false;
        const auto answer = rig.ask(rig.request("(x", 2));
        REQUIRE(answer);
        CHECK_FALSE(answer->available);
        CHECK(rig.manager->aliveCount() == 0);
    }
    SECTION("a fence the service does not list") {
        Rig rig({}, {"zinc-repl-gambit"});
        CHECK_FALSE(rig.manager->handles(rig.request("(x", 2, "b", "biwa")));
        const auto answer = rig.ask(rig.request("(x", 2, "b", "biwa"));
        REQUIRE(answer);
        CHECK_FALSE(answer->available);
        CHECK(rig.manager->aliveCount() == 0);
    }
    SECTION("an external fence") {
        Rig rig({}, {"zinc-repl:org.example.python/python"});
        CHECK(rig.manager->handles(rig.request("def f", 5, "b", "org.example.python/python")));
        CHECK_FALSE(rig.manager->handles(rig.request("(x", 2)));
        const auto answer = rig.ask(rig.request("print", 5, "b", "org.example.python/python"));
        REQUIRE(answer);
        CHECK(answer->available);
        CHECK(rig.log().first()["fence"] == "zinc-repl:org.example.python/python");
    }
}

TEST_CASE("reconcile stops a service that is no longer allowed", "[language-service][lifecycle][reconcile]") {
    REQUIRE_PYTHON();
    SECTION("package disabled or removed (the candidate disappears)") {
        Rig rig(fast());
        REQUIRE(rig.ask(rig.request("(x", 2))->available);
        rig.trusted = false;  // stands in for: trust revoked / package gone from the catalog
        rig.manager->reconcile();
        CHECK(rig.manager->aliveCount() == 0);
        REQUIRE(waitUntil([&] { return rig.logged("shutdown") == 1; }, 3000));
    }
    SECTION("the Settings switch goes off") {
        Rig rig(fast());
        REQUIRE(rig.ask(rig.request("(x", 2))->available);
        rig.allowed = false;
        rig.manager->reconcile();
        CHECK(rig.manager->aliveCount() == 0);
        CHECK_FALSE(rig.manager->handles(rig.request("(x", 2)));
    }
    SECTION("the package or its launch changed (trust key differs)") {
        Rig rig(fast());
        REQUIRE(rig.ask(rig.request("(x", 2))->available);
        rig.key = "key-2";
        rig.manager->reconcile();
        CHECK(rig.manager->aliveCount() == 0);
        REQUIRE(rig.ask(rig.request("(y", 2))->available);  // starts again, with the new key
        CHECK(rig.starts() == 2);
        rig.manager->reconcile();
        CHECK(rig.manager->aliveCount() == 1);  // unchanged: left alone
    }
    SECTION("a failed service is forgotten when it leaves, so a re-enabled package starts clean") {
        EnvVar mode("ZINC_FAKE_SERVICE_MODE", "crash-on-query");
        Rig rig(fast());
        for (int i = 0; i < 3; ++i) rig.ask(rig.request("(x", 2, QString("c%1").arg(i)));
        REQUIRE(rig.manager->status("org.example.fake-service", "fake").state == "failed");
        rig.trusted = false;
        rig.manager->reconcile();
        rig.trusted = true;
        rig.manager->reconcile();
        CHECK(rig.manager->status("org.example.fake-service", "fake").state == "stopped");
        CHECK(rig.manager->handles(rig.request("(x", 2)));
    }
}
