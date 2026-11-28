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
    future["apiVersion"] = 2;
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
