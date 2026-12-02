#include "extensions/ExtensionManifest.hpp"
#include "extensions/ExtensionProtocol.hpp"
#include "fixtures.hpp"

#include <QJsonArray>
#include <QJsonDocument>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

QJsonObject validManifest() {
    return readFixtureObject("packages/sort-lines/manifest.json");
}

ManifestIssues issuesFor(const QJsonObject& manifest) {
    const auto parsed = parseManifest(QJsonDocument(manifest).toJson());
    REQUIRE(parsed.is_err());
    return parsed.unwrap_err();
}

bool hasIssue(const ManifestIssues& issues, const QString& code, const QString& path) {
    return std::any_of(issues.cbegin(), issues.cend(), [&](const ManifestIssue& issue) {
        return issue.code == code && issue.path == path;
    });
}

QJsonObject withCommand(const QJsonObject& command) {
    QJsonObject manifest = validManifest();
    manifest["commands"] = QJsonArray{command};
    return manifest;
}

}  // namespace

TEST_CASE("the reference manifests are valid", "[extensions][manifest]") {
    const auto sort = parseManifest(readFixture("packages/sort-lines/manifest.json"));
    REQUIRE(sort.is_ok());
    const Manifest& m = sort.unwrap();
    REQUIRE(m.id == "org.example.sort-lines");
    REQUIRE(m.version == "1.0.0");
    REQUIRE(m.apiVersion == 1);
    REQUIRE(m.entry == "main.scm");
    REQUIRE(m.commands
            == QList<ManifestCommand>{{"sort", "Sort selected lines",
                                       {kCapSelectionRead, kCapSelectionReplace}}});
    REQUIRE(qualifiedCommandId(m.id, "sort") == "org.example.sort-lines/sort");

    const auto count = parseManifest(readFixture("packages/word-count/manifest.json"));
    REQUIRE(count.is_ok());
    REQUIRE(count.unwrap().commands.front().capabilities == QStringList{kCapSelectionRead});
}

TEST_CASE("manifest errors name a code and a JSON path", "[extensions][manifest]") {
    QJsonObject m = validManifest();
    m["id"] = "Not An ID";
    m["version"] = "1.0";
    m["entry"] = "../escape.scm";
    m["extra"] = true;
    m.remove("name");
    const ManifestIssues issues = issuesFor(m);
    CHECK(hasIssue(issues, "invalid-id", "$.id"));
    CHECK(hasIssue(issues, "invalid-version", "$.version"));
    CHECK(hasIssue(issues, "invalid-entry", "$.entry"));
    CHECK(hasIssue(issues, "unknown-field", "$.extra"));
    CHECK(hasIssue(issues, "missing-field", "$.name"));
}

TEST_CASE("manifest commands are checked", "[extensions][manifest]") {
    CHECK(hasIssue(issuesFor(withCommand({{"id", "sort"}, {"title", "S"},
                                          {"capabilities", QJsonArray{"network.fetch"}}})),
                   "unknown-capability", "$.commands[0].capabilities[0]"));
    CHECK(hasIssue(issuesFor(withCommand({{"id", "Sort Lines"}, {"title", "S"},
                                          {"capabilities", QJsonArray{}}})),
                   "invalid-command-id", "$.commands[0].id"));
    CHECK(hasIssue(issuesFor(withCommand({{"id", "s"}, {"title", "S"}, {"capabilities", QJsonArray{}},
                                          {"onLoad", "x"}})),
                   "unknown-field", "$.commands[0].onLoad"));
    CHECK(hasIssue(issuesFor(withCommand({{"id", "s"}, {"title", "S"},
                                          {"capabilities",
                                           QJsonArray{"selection.read", "selection.read"}}})),
                   "duplicate-capability", "$.commands[0].capabilities[1]"));

    QJsonObject duplicate = validManifest();
    const QJsonObject command{{"id", "sort"}, {"title", "S"}, {"capabilities", QJsonArray{}}};
    duplicate["commands"] = QJsonArray{command, command};
    CHECK(hasIssue(issuesFor(duplicate), "duplicate-command-id", "$.commands[1].id"));

    QJsonObject none = validManifest();
    none["commands"] = QJsonArray{};
    CHECK(hasIssue(issuesFor(none), "command-count", "$.commands"));
}

TEST_CASE("unsupported API majors and bad JSON stop validation", "[extensions][manifest]") {
    QJsonObject future = validManifest();
    future["apiVersion"] = 3;
    future["commands"] = "anything";
    const ManifestIssues issues = issuesFor(future);
    REQUIRE(issues.size() == 1);
    REQUIRE(issues.front().code == "unsupported-api");

    REQUIRE(parseManifest("{").unwrap_err().front().code == "invalid-json");
    REQUIRE(parseManifest("[]").unwrap_err().front().code == "wrong-type");
    REQUIRE(parseManifest(QByteArray(kMaxManifestBytes + 1, ' ')).unwrap_err().front().code
            == "too-large");
}

TEST_CASE("manifest runtime defaults to Biwa and accepts exact ids", "[extensions][manifest][runtime]") {
    const auto parse = [](const QJsonObject& m) { return parseManifest(QJsonDocument(m).toJson()); };
    const auto absent = parse(validManifest());
    REQUIRE(absent.is_ok());
    CHECK(absent.unwrap().runtime == SchemeRuntimeKind::Biwa);

    for (const auto& [id, kind] : {std::pair{"biwa", SchemeRuntimeKind::Biwa},
                                   std::pair{"gambit", SchemeRuntimeKind::Gambit}}) {
        QJsonObject m = validManifest();
        m["runtime"] = id;
        const auto parsed = parse(m);
        REQUIRE(parsed.is_ok());
        CHECK(parsed.unwrap().runtime == kind);
    }
}

TEST_CASE("manifest runtime rejects unknown values", "[extensions][manifest][runtime]") {
    for (const QJsonValue& bad : {QJsonValue("Gambit"), QJsonValue("python"), QJsonValue(42)}) {
        QJsonObject m = validManifest();
        m["runtime"] = bad;
        CHECK(hasIssue(issuesFor(m), "unsupported-runtime", "$.runtime"));
    }
}

// ---- Contribution points ("contributes") ---------------------------------------------------------

namespace {

QJsonObject uiManifest(const QJsonObject& contributes,
                       const QJsonArray& capabilities = {kCapUiToolbar, kCapUiContextMenu, kCapUiStatusBar,
                                                         kCapUiPanel, kCapUiDialog}) {
    QJsonObject m = validManifest();
    m["commands"] = QJsonArray{QJsonObject{{"id", "go"}, {"title", "Go"}, {"capabilities", capabilities}},
                               QJsonObject{{"id", "plain"}, {"title", "Plain"}, {"capabilities", QJsonArray{}}}};
    m["contributes"] = contributes;
    return m;
}

zinc::Result<Manifest, ManifestIssues> parseObject(const QJsonObject& m) {
    return parseManifest(QJsonDocument(m).toJson());
}

}  // namespace

TEST_CASE("manifest without contributes has none", "[extensions][manifest][contributes]") {
    const auto parsed = parseManifest(readFixture("packages/sort-lines/manifest.json"));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap().contributes.empty());
}

TEST_CASE("manifest parses every contribution point", "[extensions][manifest][contributes]") {
    const auto parsed = parseObject(uiManifest(QJsonObject{
        {"toolbar", QJsonArray{QJsonObject{{"command", "go"}, {"icon", "star"}, {"tooltip", "Do it"}},
                               QJsonObject{{"command", "go"}, {"icon", "Σ"}}}},
        {"contextMenu", QJsonArray{QJsonObject{{"command", "go"}, {"when", "selection"}},
                                   QJsonObject{{"command", "go"}}}},
        {"statusBar", QJsonArray{QJsonObject{{"id", "count"}, {"text", "0 words"}, {"command", "go"}}}},
        {"panels", QJsonArray{QJsonObject{{"id", "side"}, {"title", "Side"}, {"icon", "list"}}}}}));
    REQUIRE(parsed.is_ok());
    const Contributions& c = parsed.unwrap().contributes;
    CHECK(c.toolbar == QList<ToolbarContribution>{{"go", "star", "Do it"}, {"go", "Σ", ""}});
    CHECK(c.contextMenu == QList<ContextMenuContribution>{{"go", "selection"}, {"go", "always"}});
    CHECK(c.statusBar == QList<StatusBarContribution>{{"count", "0 words", "go"}});
    CHECK(c.panels == QList<PanelContribution>{{"side", "Side", "list"}});
    CHECK_FALSE(c.empty());
}

TEST_CASE("manifest rejects bad contributions with zero effect", "[extensions][manifest][contributes]") {
    const auto toolbar = [](const QJsonObject& item) {
        return uiManifest(QJsonObject{{"toolbar", QJsonArray{item}}});
    };
    // Unknown fields, wrong types, unknown commands.
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"widgets", QJsonArray{}}})), "unknown-field",
                   "$.contributes.widgets"));
    CHECK(hasIssue(issuesFor(toolbar({{"command", "go"}, {"onClick", "x"}})), "unknown-field",
                   "$.contributes.toolbar[0].onClick"));
    CHECK(hasIssue(issuesFor(toolbar({{"command", 7}})), "wrong-type", "$.contributes.toolbar[0].command"));
    CHECK(hasIssue(issuesFor(toolbar({{"command", "nope"}})), "unknown-command",
                   "$.contributes.toolbar[0].command"));
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"toolbar", 3}})), "wrong-type", "$.contributes.toolbar"));
    // Icons are glyphs or fixed names, never paths or URLs.
    for (const QString icon : {"icons/x.png", "https://x.test/i.png", "C:\\x.ico", "unknown-name", "ABCDE", "file.png"}) {
        INFO(icon.toStdString());
        CHECK(hasIssue(issuesFor(toolbar({{"command", "go"}, {"icon", icon}})), "invalid-icon",
                       "$.contributes.toolbar[0].icon"));
    }
    // when
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"contextMenu", QJsonArray{QJsonObject{{"command", "go"}, {"when", "never"}}}}})),
                   "invalid-when", "$.contributes.contextMenu[0].when"));
    // Counts
    QJsonArray many;
    for (int i = 0; i < kMaxToolbarItems + 1; ++i) many.append(QJsonObject{{"command", "go"}});
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"toolbar", many}})), "too-many", "$.contributes.toolbar"));
    // Duplicate ids, bad ids
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"panels", QJsonArray{QJsonObject{{"id", "a"}, {"title", "A"}},
                                                                          QJsonObject{{"id", "a"}, {"title", "B"}}}}})),
                   "duplicate-id", "$.contributes.panels[1].id"));
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"statusBar", QJsonArray{QJsonObject{{"id", "Bad Id"}, {"text", "x"}}}}})),
                   "invalid-id", "$.contributes.statusBar[0].id"));
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"statusBar", QJsonArray{QJsonObject{{"id", "s"}, {"text", QString(500, 'x')}}}}})),
                   "too-long", "$.contributes.statusBar[0].text"));
}

TEST_CASE("manifest gates contributions behind ui capabilities", "[extensions][manifest][contributes][capabilities]") {
    CHECK(knownCapabilities().contains(kCapUiToolbar));
    CHECK(knownCapabilities().contains(kCapUiDialog));
    const QJsonArray none;  // the command declares no ui capability
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"toolbar", QJsonArray{QJsonObject{{"command", "plain"}}}}}, none)),
                   "capability-missing", "$.contributes.toolbar[0].command"));
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"contextMenu", QJsonArray{QJsonObject{{"command", "plain"}}}}}, none)),
                   "capability-missing", "$.contributes.contextMenu[0].command"));
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"statusBar", QJsonArray{QJsonObject{{"id", "s"}, {"text", "x"}, {"command", "plain"}}}}}, none)),
                   "capability-missing", "$.contributes.statusBar[0].command"));
    // A status item or panel needs some command with ui.statusBar / ui.panel to ever update it.
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"statusBar", QJsonArray{QJsonObject{{"id", "s"}, {"text", "x"}}}}}, none)),
                   "capability-missing", "$.contributes.statusBar[0]"));
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{{"panels", QJsonArray{QJsonObject{{"id", "p"}, {"title", "P"}}}}}, none)),
                   "capability-missing", "$.contributes.panels[0]"));
    // Unknown capability names are still rejected.
    CHECK(hasIssue(issuesFor(uiManifest(QJsonObject{}, QJsonArray{"ui.everything"})), "unknown-capability",
                   "$.commands[0].capabilities[0]"));
    // Application API capabilities are known and accepted in manifests.
    for (const QString& cap : {kCapWorkspaceRead, kCapWorkspaceWrite, kCapDocumentRead,
                               kCapDocumentWrite, kCapContextRead, kCapUiNavigate}) {
        CHECK(knownCapabilities().contains(cap));
    }
    const QJsonArray apiCaps{kCapWorkspaceRead, kCapWorkspaceWrite, kCapDocumentRead,
                             kCapDocumentWrite, kCapContextRead, kCapUiNavigate};
    CHECK(parseManifest(QJsonDocument(uiManifest(QJsonObject{}, apiCaps)).toJson()).is_ok());
}

TEST_CASE("manifest icon rules", "[extensions][manifest][contributes]") {
    CHECK(iconGlyph("star") == "★");
    CHECK(iconGlyph("Σ") == "Σ");
    CHECK(iconGlyph("🧩") == "🧩");
    CHECK(iconGlyph("icons/x.png").isEmpty());
    CHECK(iconGlyph("nope").isEmpty());
    CHECK(iconGlyph("").isEmpty());
    for (const QString& name : knownIconNames()) CHECK_FALSE(iconGlyph(name).isEmpty());
    CHECK(isValidContributionId("side-panel"));
    CHECK_FALSE(isValidContributionId("Side"));
}

TEST_CASE("the ui-demo reference package is valid", "[extensions][manifest][contributes]") {
    const auto parsed = parseManifest(readFixture("packages/ui-demo/manifest.json"));
    REQUIRE(parsed.is_ok());
    const Manifest& m = parsed.unwrap();
    CHECK(m.id == "org.example.ui-demo");
    CHECK(m.contributes.toolbar.size() == 1);
    CHECK(m.contributes.contextMenu.front().when == "selection");
    CHECK(m.contributes.statusBar.front().id == "words");
    CHECK(m.contributes.panels.front().id == "stats");
    CHECK(m.commands.size() == 3);
}

// ---- API v2: contributes.repls (plan/language-providers.md, milestone 2) ----------------------

namespace {

QJsonObject launch(const QString& command, const QJsonArray& args = {}) {
    return QJsonObject{{"command", command}, {"args", args}};
}

QJsonObject pythonRepl() {
    return QJsonObject{{"id", "python"},
                       {"label", "Python"},
                       {"protocol", 1},
                       {"language", "python"},
                       {"entry", QJsonObject{{"linux", launch("python3", {"-u", "adapter.py"})},
                                             {"macos", launch("python3", {"-u", "adapter.py"})},
                                             {"windows", launch("python.exe", {"adapter.py"})}}}};
}

QJsonObject providerOnly(const QJsonObject& repl = pythonRepl()) {
    return QJsonObject{{"id", "org.example.python"},
                       {"name", "Python REPL"},
                       {"version", "0.1.0"},
                       {"apiVersion", 2},
                       {"contributes", QJsonObject{{"repls", QJsonArray{repl}}}}};
}

QJsonObject withEntry(const QString& key, const QJsonValue& value) {
    QJsonObject repl = pythonRepl();
    repl[key] = value;
    return providerOnly(repl);
}

QJsonObject withLaunch(const QJsonObject& l) {
    QJsonObject repl = pythonRepl();
    repl["entry"] = QJsonObject{{"linux", l}};
    return providerOnly(repl);
}

}  // namespace

TEST_CASE("a provider-only v2 manifest declares a REPL without Scheme files", "[extensions][manifest][repls]") {
    const auto parsed = parseManifest(QJsonDocument(providerOnly()).toJson());
    REQUIRE(parsed.is_ok());
    const Manifest m = parsed.unwrap();
    CHECK(m.apiVersion == 2);
    CHECK(m.entry.isEmpty());
    CHECK(m.commands.isEmpty());
    REQUIRE(m.contributes.repls.size() == 1);
    const ReplContribution& r = m.contributes.repls.front();
    CHECK(r.id == "python");
    CHECK(r.label == "Python");
    CHECK(r.language == "python");
    CHECK(r.protocol == 1);
    CHECK(r.entry.value("linux") == ReplLaunchSpec{"python3", {"-u", "adapter.py"}});
    CHECK(r.entry.value("windows").command == "python.exe");
    CHECK_FALSE(m.contributes.empty());
    CHECK(externalReplFence(m.id, r.id) == "zinc-repl:org.example.python/python");
    CHECK(qualifiedReplId(m.id, r.id) == "org.example.python/python");
}

TEST_CASE("a v2 package may combine commands and REPLs", "[extensions][manifest][repls]") {
    QJsonObject m = validManifest();
    m["apiVersion"] = 2;
    m["contributes"] = QJsonObject{{"repls", QJsonArray{pythonRepl()}}};
    const auto parsed = parseManifest(QJsonDocument(m).toJson());
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap().commands.size() == 1);
    CHECK(parsed.unwrap().contributes.repls.size() == 1);
}

TEST_CASE("v1 manifests parse as before and cannot contribute REPLs", "[extensions][manifest][repls]") {
    // The unchanged reference packages stay valid.
    CHECK(parseManifest(readFixture("packages/sort-lines/manifest.json")).is_ok());
    QJsonObject m = validManifest();
    m["contributes"] = QJsonObject{{"repls", QJsonArray{pythonRepl()}}};
    CHECK(hasIssue(issuesFor(m), "unknown-field", "$.contributes.repls"));
    // v1 still requires entry and commands.
    QJsonObject bare = providerOnly();
    bare["apiVersion"] = 1;
    const ManifestIssues issues = issuesFor(bare);
    CHECK(hasIssue(issues, "missing-field", "$.entry"));
    CHECK(hasIssue(issues, "missing-field", "$.commands"));
}

TEST_CASE("a v2 manifest must declare something to run", "[extensions][manifest][repls]") {
    QJsonObject none = providerOnly();
    none.remove("contributes");
    CHECK(hasIssue(issuesFor(none), "nothing-to-run", "$"));
    none["contributes"] = QJsonObject{{"repls", QJsonArray{}}};
    CHECK(hasIssue(issuesFor(none), "nothing-to-run", "$"));
    // entry and commands come together
    QJsonObject half = providerOnly();
    half["entry"] = "main.scm";
    CHECK(hasIssue(issuesFor(half), "missing-field", "$.commands"));
}

TEST_CASE("provider ids are validated strictly", "[extensions][manifest][repls]") {
    for (const char* bad : {"Python", "py thon", "py_thon", "-py", "py--thon", "py/thon", "py:thon", ""}) {
        CAPTURE(bad);
        QJsonObject repl = pythonRepl();
        repl["id"] = bad;
        const ManifestIssues issues = issuesFor(providerOnly(repl));
        const bool flagged = hasIssue(issues, "invalid-id", "$.contributes.repls[0].id")
                             || hasIssue(issues, "empty-field", "$.contributes.repls[0].id");
        CHECK(flagged);
    }
    for (const char* ok : {"python", "py-3", "a1"}) {
        QJsonObject repl = pythonRepl();
        repl["id"] = ok;
        CHECK(parseManifest(QJsonDocument(providerOnly(repl)).toJson()).is_ok());
    }
}

TEST_CASE("package ids that would not make a safe fence are rejected", "[extensions][manifest][repls]") {
    for (const char* bad : {"org.example python", "org.example.py/thon", "org.example.py`", "no-dot", "Org.Example.x"}) {
        QJsonObject m = providerOnly();
        m["id"] = bad;
        CHECK(hasIssue(issuesFor(m), "invalid-id", "$.id"));
    }
}

TEST_CASE("built-in provider names are reserved", "[extensions][manifest][repls]") {
    for (const char* reserved : {"biwa", "gambit"}) {
        QJsonObject repl = pythonRepl();
        repl["id"] = reserved;
        CHECK(hasIssue(issuesFor(providerOnly(repl)), "reserved-id", "$.contributes.repls[0].id"));
    }
    CHECK(isReservedReplFence("zinc-repl"));
    CHECK(isReservedReplFence("zinc-repl-gambit"));
    CHECK(isReservedReplFence("zinc-repl:org.example.python/python"));
    CHECK_FALSE(isReservedReplFence("python"));
    // A derived fence can never equal a built-in one.
    CHECK(externalReplFence("org.example.p", "gambit") != "zinc-repl-gambit");
}

TEST_CASE("repl contributions are counted and checked for duplicates", "[extensions][manifest][repls]") {
    QJsonObject m = providerOnly();
    m["contributes"] = QJsonObject{{"repls", QJsonArray{pythonRepl(), pythonRepl()}}};
    CHECK(hasIssue(issuesFor(m), "duplicate-id", "$.contributes.repls[1].id"));

    QJsonArray many;
    for (int i = 0; i < kMaxReplsPerPackage + 1; ++i) {
        QJsonObject repl = pythonRepl();
        repl["id"] = QString("lang-%1").arg(i);
        many.append(repl);
    }
    m["contributes"] = QJsonObject{{"repls", many}};
    CHECK(hasIssue(issuesFor(m), "too-many", "$.contributes.repls"));
}

TEST_CASE("repl fields are required and typed", "[extensions][manifest][repls]") {
    QJsonObject noLabel = pythonRepl();
    noLabel.remove("label");
    CHECK(hasIssue(issuesFor(providerOnly(noLabel)), "missing-field", "$.contributes.repls[0].label"));
    QJsonObject noProtocol = pythonRepl();
    noProtocol.remove("protocol");
    CHECK(hasIssue(issuesFor(providerOnly(noProtocol)), "missing-field", "$.contributes.repls[0].protocol"));
    CHECK(hasIssue(issuesFor(withEntry("protocol", 2)), "unsupported-protocol", "$.contributes.repls[0].protocol"));
    CHECK(hasIssue(issuesFor(withEntry("protocol", "1")), "wrong-type", "$.contributes.repls[0].protocol"));
    CHECK(hasIssue(issuesFor(withEntry("entry", QJsonObject{})), "empty-field", "$.contributes.repls[0].entry"));
    CHECK(hasIssue(issuesFor(withEntry("entry", QJsonObject{{"plan9", launch("x")}})), "unknown-field",
                   "$.contributes.repls[0].entry.plan9"));
    CHECK(hasIssue(issuesFor(withEntry("language", "Py Thon")), "invalid-language", "$.contributes.repls[0].language"));
    CHECK(hasIssue(issuesFor(withEntry("surprise", 1)), "unknown-field", "$.contributes.repls[0].surprise"));
    CHECK(hasIssue(issuesFor(withEntry("label", QString(41, 'x'))), "too-long", "$.contributes.repls[0].label"));
}

TEST_CASE("launch commands and arguments cannot escape the package or reach a shell",
          "[extensions][manifest][repls]") {
    const QString commandAt = "$.contributes.repls[0].entry.linux.command";
    const QString argAt = "$.contributes.repls[0].entry.linux.args[0]";
    for (const char* bad : {"../python", "/usr/bin/python3", "./../x", "bin/../x", "a b", "python3;ls",
                            "python3 -u", "$(x)", "C:\\python.exe", "bin\\adapter", "..", ".", "./", "bin//x",
                            "-python", "python3|x", "a`b`"}) {
        CAPTURE(bad);
        CHECK(hasIssue(issuesFor(withLaunch(launch(bad))), "invalid-command", commandAt));
    }
    for (const char* bad : {"../adapter.py", "/etc/passwd", "a b", "x;y", "--config=/etc/x", "-c; rm", "-",
                            "--", "bin\\x", "~/x", "--dir=..", "$HOME", "a/../b", "./"}) {
        CAPTURE(bad);
        CHECK(hasIssue(issuesFor(withLaunch(launch("python3", {bad}))), "invalid-arg", argAt));
    }
    CHECK(hasIssue(issuesFor(withLaunch(launch("python3", {1}))), "wrong-type", argAt));
    CHECK(hasIssue(issuesFor(withLaunch(QJsonObject{})), "missing-field",
                   "$.contributes.repls[0].entry.linux.command"));
    QJsonArray tooMany;
    for (int i = 0; i <= kMaxReplArgs; ++i) tooMany.append("-u");
    CHECK(hasIssue(issuesFor(withLaunch(launch("python3", tooMany))), "too-many",
                   "$.contributes.repls[0].entry.linux.args"));
}

TEST_CASE("launch commands accept program names and package paths", "[extensions][manifest][repls]") {
    CHECK(isValidReplCommand("python3"));
    CHECK(isValidReplCommand("python.exe"));
    CHECK(isValidReplCommand("g++"));
    CHECK(isValidReplCommand("./adapter"));
    CHECK(isValidReplCommand("bin/adapter.sh"));
    CHECK(isPackageRelativeCommand("./adapter"));
    CHECK_FALSE(isPackageRelativeCommand("python3"));
    CHECK(isValidReplArg("-u"));
    CHECK(isValidReplArg("--quiet"));
    CHECK(isValidReplArg("adapter.py"));
    CHECK(isValidReplArg("./lib/adapter.py"));
    CHECK(normalizedPackagePath("./lib/x.py") == "lib/x.py");
    CHECK(normalizedPackagePath("lib/../x.py").isEmpty());
    // Args are normalised when parsed.
    const auto parsed = parseManifest(QJsonDocument(withLaunch(launch("./run", {"./adapter.py"}))).toJson());
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap().contributes.repls.front().entry.value("linux").args == QStringList{"adapter.py"});
}

TEST_CASE("platform keys", "[extensions][manifest][repls]") {
    CHECK(knownPlatformKeys() == QStringList{"linux", "macos", "windows"});
#if defined(Q_OS_LINUX)
    CHECK(currentPlatformKey() == "linux");
#endif
}
