#include "extensions/ExtensionManifest.hpp"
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
