// Service-level tests of the application API (src/application/, docs/application-api.md).
// Pure parts (schema, revisions, tree, envelope) need no storage; operations run against a real
// DataStore through the headless adapters (src/ui/application/DataStoreServices).
#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "application/Dispatcher.hpp"
#include "application/Envelope.hpp"
#include "application/Limits.hpp"
#include "application/Operations.hpp"
#include "application/Revision.hpp"
#include "application/Schema.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"

namespace Catch {
template <>
struct StringMaker<QString> {
    static std::string convert(const QString& value) { return "\"" + value.toStdString() + "\""; }
};
} // namespace Catch

namespace {

using namespace zinc::application;

struct Fixture {
    QTemporaryDir dir;
    zinc::ui::DataStore store;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    Dispatcher dispatcher;

    explicit Fixture(const QString& name = QStringLiteral("a.db")) {
        const auto old = qgetenv("ZINC_DB_PATH");
        qputenv("ZINC_DB_PATH", dir.filePath(name).toUtf8());
        REQUIRE(store.initialize());
        if (old.isNull()) qunsetenv("ZINC_DB_PATH");
        else qputenv("ZINC_DB_PATH", old);
        services = std::make_unique<zinc::ui::DataStoreServices>(store);
    }

    ExecutionContext ctx(bool unbounded = false) const { return services->context(unbounded); }

    ResponseEnvelope call(const QString& method, const QJsonObject& params = {}, const ExecutionContext* context = nullptr,
                          const QString& workspace = {}) {
        QJsonObject req{{"apiVersion", 1}, {"id", "r1"}, {"method", method}, {"params", params}};
        if (!workspace.isEmpty()) req.insert("workspace", workspace);
        const auto c = context ? *context : ctx();
        return dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), c);
    }
};

QString codeOf(const ResponseEnvelope& r) { return r.ok ? QString() : codeString(r.error.code); }

QJsonObject jsonOf(const QByteArray& bytes) { return QJsonDocument::fromJson(bytes).object(); }

// Every successful result must conform to the operation's own result schema.
void checkConforms(Fixture& f, const QString& method, const ResponseEnvelope& r) {
    REQUIRE(r.ok);
    const auto* op = f.dispatcher.registry().find(method);
    REQUIRE(op);
    const auto violation = validateAgainstSchema(r.result, op->result, QStringLiteral("result"));
    INFO(method.toStdString() << " " << (violation ? violation->path.toStdString() + ": " + violation->message.toStdString() : ""));
    CHECK_FALSE(violation.has_value());
}

} // namespace

TEST_CASE("application: schema subset validator", "[qml][application][schema]") {
    const auto schema = parseSchema(R"({"type":"object","additionalProperties":false,"required":["a"],
        "properties":{"a":{"type":"string","minLength":1,"maxLength":3},"n":{"type":"integer","minimum":0,"maximum":5},
        "e":{"enum":["x","y"]},"l":{"type":"array","minItems":1,"maxItems":2,"items":{"$ref":"#/$defs/S"}},
        "k":{"const":"only"},"nul":{"type":["string","null"]},"p":{"type":"string","pattern":"^[a-z]+$"}},
        "$defs":{"S":{"type":"string"}}})");
    const auto check = [&](const QString& json) { return validateAgainstSchema(QJsonDocument::fromJson(json.toUtf8()).object(), schema); };
    CHECK_FALSE(check(R"({"a":"ok"})").has_value());
    CHECK(check(R"({})")->keyword == "required");
    CHECK(check(R"({"a":"ok","zz":1})")->keyword == "additionalProperties");
    CHECK(check(R"({"a":""})")->keyword == "minLength");
    CHECK(check(R"({"a":"abcd"})")->keyword == "maxLength");
    CHECK(check(R"({"a":"é€"})")->keyword == "maxLength");  // measured in UTF-8 bytes
    CHECK(check(R"({"a":1})")->keyword == "type");
    CHECK(check(R"({"a":"a","n":1.5})")->keyword == "type");
    CHECK(check(R"({"a":"a","n":9})")->keyword == "maximum");
    CHECK(check(R"({"a":"a","e":"z"})")->keyword == "enum");
    CHECK(check(R"({"a":"a","l":[]})")->keyword == "minItems");
    CHECK(check(R"({"a":"a","l":["1","2","3"]})")->keyword == "maxItems");
    CHECK(check(R"({"a":"a","l":[1]})")->path == "params.l[0]");
    CHECK(check(R"({"a":"a","k":"other"})")->keyword == "const");
    CHECK_FALSE(check(R"({"a":"a","nul":null})").has_value());
    CHECK(check(R"({"a":"a","p":"ABC"})")->keyword == "pattern");
}

TEST_CASE("application: revision tokens", "[qml][application][revision]") {
    const auto a = revisionFor("p1", "text");
    CHECK(a == revisionFor("p1", "text"));
    CHECK(a != revisionFor("p1", "text2"));
    CHECK(a != revisionFor("p2", "text"));
    CHECK(a.startsWith("r1-"));
    CHECK(isWellFormedRevision(a));
    CHECK_FALSE(isWellFormedRevision("bad token"));
    CHECK_FALSE(isWellFormedRevision(QString()));
}

TEST_CASE("application: tree building follows the legacy rules", "[qml][application][tree]") {
    const QList<NotebookRow> notebooks{{"n1", "One"}, {"n2", "Two"}};
    const QList<PageRow> pages{
        {"a", "n1", "A", "", "", false}, {"b", "n1", "B", "a", "", false}, {"orphan", "n1", "Orphan", "elsewhere", "", false},
        {"x", "n2", "X", "", "", false}, {"loose", "", "Loose", "", "", false}, {"ghost", "nope", "Ghost", "", "", false},
        {"s", "n2", "Self", "s", "", false}};
    const auto tree = buildTree(notebooks, pages, true);
    REQUIRE(tree.notebooks.size() == 2);
    REQUIRE(tree.notebooks[0].pages.size() == 2);  // A and the orphan (parent is not in the same notebook)
    CHECK(tree.notebooks[0].pages[0].children.size() == 1);
    CHECK(tree.notebooks[0].pages[1].pageId == "orphan");
    CHECK(tree.notebooks[1].pages.size() == 1);  // a self-parented page is not a root
    REQUIRE(tree.loose.has_value());
    CHECK(tree.loose->size() == 1);  // pages naming an unlisted notebook are omitted
    CHECK_FALSE(buildTree(notebooks, pages, false).loose.has_value());
    CHECK_FALSE(buildTree(notebooks, {}, true).loose.has_value());
}

TEST_CASE("application: envelope parsing and serialization", "[qml][application][envelope]") {
    const auto bad = [](const QByteArray& frame) { return parseRequest(frame); };
    CHECK(bad("not json").error.code == ErrorCode::InvalidRequest);
    CHECK(bad("not json").id.isNull());
    CHECK(bad("[]").error.code == ErrorCode::InvalidRequest);
    CHECK(bad("").error.code == ErrorCode::InvalidRequest);
    CHECK(bad(R"({"id":"a","method":"m"})").error.details.value("field").toString() == "apiVersion");
    CHECK(bad(R"({"apiVersion":1,"method":"m"})").error.details.value("field").toString() == "id");
    CHECK(bad(R"({"apiVersion":1,"id":"a"})").error.details.value("field").toString() == "method");
    CHECK(bad(R"({"apiVersion":1.5,"id":"a","method":"m"})").error.details.value("field").toString() == "apiVersion");
    CHECK(bad(R"({"apiVersion":1,"id":"has space","method":"m"})").error.details.value("field").toString() == "id");
    CHECK(bad(R"({"apiVersion":1,"id":"a","method":"m","extra":1})").error.details.value("field").toString() == "extra");
    CHECK(bad(R"({"apiVersion":1,"id":"a","method":"m","params":[]})").error.details.value("field").toString() == "params");
    // The id is echoed when it is usable.
    CHECK(bad(R"({"apiVersion":1,"id":"keep","method":"m","extra":1})").id.toString() == "keep");
    const auto ok = parseRequest(R"({"apiVersion":1,"id":"a:b.c-1","method":"x.y","workspace":"w","params":{"k":1}})");
    REQUIRE(ok.request.has_value());
    CHECK(ok.request->workspace == "w");
    CHECK(ok.request->params.value("k").toInt() == 1);
    CHECK(parseRequest(QByteArray(limits::kMaxFrameBytes + 1, ' ')).error.code == ErrorCode::LimitExceeded);

    ResponseEnvelope r;
    r.id = "id1";
    r.ok = true;
    r.workspace = "w";
    r.result = QJsonObject{{"z", 1}, {"a", 2}};
    CHECK(serializeResponse(r) == QByteArray(R"({"apiVersion":1,"id":"id1","ok":true,"workspace":"w","result":{"a":2,"z":1}})"));
    r.ok = false;
    r.error = makeError(ErrorCode::NotFound, "gone", QJsonObject{{"id", "x"}});
    CHECK(serializeResponse(r) == QByteArray(R"({"apiVersion":1,"id":"id1","ok":false,"workspace":"w","error":{"code":"not-found","message":"gone","details":{"id":"x"}}})"));
    CHECK(exitStatusFor(ErrorCode::NotFound) == 1);
    CHECK(exitStatusFor(ErrorCode::InvalidArguments) == 2);
    CHECK(exitStatusFor(ErrorCode::WorkspaceUnavailable) == 3);
    CHECK(exitStatusFor(ErrorCode::InternalError) == 4);
    for (const auto code : {ErrorCode::InvalidRequest, ErrorCode::StaleTarget, ErrorCode::DocumentBusy, ErrorCode::SaveFailed}) {
        CHECK(parseCode(codeString(code)) == code);
    }
}

TEST_CASE("application: dispatcher checks version, method, capability, workspace and arguments", "[qml][application][dispatch]") {
    Fixture f;

    SECTION("version and method") {
        QJsonObject v2{{"apiVersion", 2}, {"id", "v"}, {"method", "tree.get"}};
        auto r = f.dispatcher.dispatch(QJsonDocument(v2).toJson(), f.ctx());
        CHECK(codeOf(r) == "unsupported-version");
        CHECK(r.error.details.value("supported").toArray().at(0).toInt() == 1);
        CHECK(r.apiVersion == 1);
        // api.describe answers any version.
        v2.insert("method", "api.describe");
        CHECK(f.dispatcher.dispatch(QJsonDocument(v2).toJson(), f.ctx()).ok);
        CHECK(codeOf(f.call("nope.nothing")) == "unsupported-operation");
        CHECK(codeOf(f.call("future.reserved")) == "unsupported-operation");
    }

    SECTION("arguments") {
        auto r = f.call("pages.create", {{"title", "T"}, {"bogus", 1}});
        CHECK(codeOf(r) == "invalid-arguments");
        CHECK(r.error.details.value("path").toString() == "params.bogus");
        CHECK(codeOf(f.call("pages.create", {{"title", 5}})) == "invalid-arguments");
        CHECK(codeOf(f.call("tree.get", {{"includeLoose", "yes"}})) == "invalid-arguments");
        CHECK(codeOf(f.call("pages.get", {{"pageId", "a"}, {"title", "b"}})) == "invalid-arguments");
        CHECK(f.call("pages.get", {{"pageId", "a"}, {"title", "b"}}).error.message == "Provide exactly one of --id or --name");
        CHECK(f.call("pages.get", {}).error.message == "Provide exactly one of --id or --name");
        CHECK(codeOf(f.call("pages.export", {{"pageId", "x"}, {"format", "pdf"}})) == "invalid-arguments");
        CHECK(f.call("notebooks.create", {{"name", ""}}).error.message == "Notebook name is required");
        CHECK(f.call("notebooks.create", {{"name", "   "}}).error.message == "Notebook name is required");
        CHECK(codeOf(f.call("notebooks.create", {{"name", QString(2000, 'x')}})) == "invalid-arguments");
    }

    SECTION("capabilities") {
        auto readOnly = f.ctx();
        readOnly.capabilities = {capability::kWorkspaceRead};
        auto r = f.call("pages.delete", {{"pageId", "p"}}, &readOnly);
        CHECK(codeOf(r) == "permission-denied");
        CHECK(r.error.details.value("capability").toString() == "workspace.write");
        CHECK(codeOf(f.call("pages.get", {{"pageId", "p"}}, &readOnly)) == "permission-denied");
        CHECK(f.call("tree.get", {}, &readOnly).ok);
        // A request cannot raise its own grant.
        QJsonObject sneaky{{"apiVersion", 1}, {"id", "s"}, {"method", "pages.delete"}, {"capabilities", QJsonArray{"workspace.write"}}};
        CHECK(codeOf(f.dispatcher.dispatch(QJsonDocument(sneaky).toJson(), readOnly)) == "invalid-request");
        // api.describe reports what is not available to this caller.
        const auto described = f.call("api.describe", {}, &readOnly);
        REQUIRE(described.ok);
        for (const auto& value : described.result.value("operations").toArray()) {
            const auto op = value.toObject();
            if (op.value("name").toString() == "pages.delete") {
                CHECK_FALSE(op.value("available").toBool());
                CHECK(op.value("unavailableReason").toString() == "missing-capability");
            }
            if (op.value("name").toString() == "tree.get") CHECK(op.value("available").toBool());
        }
        CHECK(described.result.value("capabilities").toArray().size() == 1);
    }

    SECTION("workspace token") {
        const auto described = f.call("api.describe");
        REQUIRE(described.ok);
        const auto token = described.result.value("workspace").toString();
        CHECK(token == "compatibility");
        CHECK(described.workspace == token);
        CHECK(f.call("tree.get", {}, nullptr, token).ok);
        auto mismatch = f.call("tree.get", {}, nullptr, "another-workspace");
        CHECK(codeOf(mismatch) == "workspace-unavailable");
        CHECK(mismatch.error.details.value("reason").toString() == "mismatch");
        CHECK(mismatch.workspace == token);

        // No workspace: describe works, everything else is unavailable.
        const auto none = zinc::ui::unavailableContext("none-open", QString());
        const auto d = f.call("api.describe", {}, &none);
        REQUIRE(d.ok);
        CHECK(d.result.value("workspace").isNull());
        CHECK_FALSE(d.workspace.has_value());
        auto r = f.call("tree.get", {}, &none);
        CHECK(codeOf(r) == "workspace-unavailable");
        CHECK(r.error.details.value("reason").toString() == "none-open");
        CHECK(r.error.message.startsWith("No workspace is open."));
        CHECK(codeOf(f.call("tree.get", {}, &none, "x")) == "workspace-unavailable");
        auto locked = zinc::ui::unavailableContext("locked", "busy");
        CHECK(f.call("tree.get", {}, &locked).error.details.value("reason").toString() == "locked");
    }

    SECTION("cancellation and origin") {
        auto cancelled = f.ctx();
        cancelled.cancellation.cancel();
        CHECK(codeOf(f.call("tree.get", {}, &cancelled)) == "cancelled");
        CHECK(f.call("tree.get", {}, &cancelled).error.details.isEmpty());
    }

    SECTION("duplicate request ids on one connection") {
        RequestLedger ledger;
        const QByteArray frame = R"({"apiVersion":1,"id":"same","method":"tree.get"})";
        CHECK(f.dispatcher.dispatch(frame, f.ctx(), &ledger).ok);
        const auto dup = f.dispatcher.dispatch(frame, f.ctx(), &ledger);
        CHECK(codeOf(dup) == "duplicate-request");
        CHECK(dup.error.details.value("state").toString() == "completed");
        RequestLedger other;
        CHECK(f.dispatcher.dispatch(frame, f.ctx(), &other).ok);
        // The ledger forgets ids beyond the last 256.
        RequestLedger small;
        for (int i = 0; i < limits::kRecentRequestIds + 5; ++i) {
            const auto id = QStringLiteral("id-%1").arg(i);
            CHECK_FALSE(small.begin(id).has_value());
            small.finish(id);
        }
        CHECK_FALSE(small.begin("id-0").has_value());
        CHECK(small.begin("id-0") == QString("in-flight"));
        CHECK(small.begin("id-%1").has_value() == false);
    }
}

TEST_CASE("application: api.describe advertises exactly the implemented operations", "[qml][application][describe]") {
    Fixture f;
    const auto r = f.call("api.describe");
    REQUIRE(r.ok);
    QStringList names;
    for (const auto& value : r.result.value("operations").toArray()) {
        const auto op = value.toObject();
        names << op.value("name").toString();
        CHECK(op.value("since").toInt() == 1);
        CHECK(op.value("params").isObject());
        CHECK(op.value("result").isObject());
        // context.get, selection.get, selection.replace need an origin and pages.open needs UI + ui.navigate:
        // the headless fixture has none of these.
        const auto name = op.value("name").toString();
        const bool expectedAvailable = (name != "context.get" && name != "pages.open"
                                        && name != "selection.get" && name != "selection.replace");
        CHECK(op.value("available").toBool() == expectedAvailable);
        if (!expectedAvailable) {
            const QString expectedReason = (name == "selection.replace") ? QStringLiteral("origin-required")
                                                                         : QStringLiteral("missing-capability");
            CHECK(op.value("unavailableReason").toString() == expectedReason);
        }
    }
    names.sort();
    CHECK(names == QStringList{"api.describe", "blocks.delete", "blocks.insert", "blocks.list", "blocks.move", "blocks.update",
                               "context.get", "documents.edit", "journal.daily", "journal.ensureDaily",
                               "notebooks.create", "notebooks.delete", "notebooks.list", "notebooks.rename",
                               "pages.create", "pages.createFromTemplate", "pages.delete", "pages.export", "pages.get",
                               "pages.history.get", "pages.history.list", "pages.list", "pages.move",
                               "pages.open", "pages.rename", "pages.search", "pages.setMarkdown",
                               "selection.get", "selection.replace", "templates.list", "trash.list", "trash.restore", "tree.get"});
    CHECK(r.result.value("supportedVersions").toArray().at(0).toInt() == 1);
    CHECK(r.result.value("limits").toObject().value("maxFrameBytes").toInteger() == limits::kMaxFrameBytes);
    CHECK(r.result.value("capabilities").toArray().size() == 4);
    const auto one = f.call("api.describe", {{"operation", "pages.get"}});
    REQUIRE(one.ok);
    CHECK(one.result.value("operations").toArray().size() == 1);
    CHECK(codeOf(f.call("api.describe", {{"operation", "future.reserved"}})) == "unsupported-operation");
    checkConforms(f, "api.describe", r);
    // Mutating operations are marked so transports never retry them.
    for (const auto& value : r.result.value("operations").toArray()) {
        const auto op = value.toObject();
        const auto name = op.value("name").toString();
        CHECK(op.value("mutates").toBool() == (name == "notebooks.create" || name == "notebooks.delete" || name == "notebooks.rename"
                                               || name == "pages.create" || name == "pages.createFromTemplate"
                                               || name == "pages.delete" || name == "pages.move" || name == "pages.rename"
                                               || name == "pages.setMarkdown" || name == "blocks.insert" || name == "blocks.update"
                                               || name == "blocks.delete" || name == "blocks.move" || name == "documents.edit"
                                               || name == "journal.ensureDaily"
                                               || name == "selection.replace" || name == "trash.restore"));
    }
}

TEST_CASE("application: tree.get, pages.get and pages.export", "[qml][application][read]") {
    Fixture f;
    const auto tree = f.call("tree.get");
    checkConforms(f, "tree.get", tree);
    const auto notebooks = tree.result.value("notebooks").toArray();
    REQUIRE(notebooks.size() == 2);
    CHECK(notebooks.at(0).toObject().value("notebookId").toString() == "00000000-0000-0000-0000-000000000001");
    CHECK(tree.result.value("loose").isNull());

    const auto loose = f.call("pages.create", {{"title", "Loose"}, {"loose", true}});
    REQUIRE(loose.ok);
    checkConforms(f, "pages.create", loose);
    const auto looseId = loose.result.value("pageId").toString();
    const auto withLoose = f.call("tree.get");
    CHECK(withLoose.result.value("loose").toObject().value("pages").toArray().size() == 1);
    CHECK(f.call("tree.get", {{"includeLoose", false}}).result.value("loose").isNull());

    REQUIRE(f.store.savePageContentMarkdown(looseId, "# Hi\n\nBody"));
    const auto byId = f.call("pages.get", {{"pageId", looseId}});
    checkConforms(f, "pages.get", byId);
    CHECK(byId.result.value("markdown").toString() == "# Hi\n\nBody");
    const auto page = byId.result.value("page").toObject();
    CHECK(page.value("kind").toString() == "note");
    CHECK(page.value("notebookId").isNull());
    CHECK(page.value("parentId").isNull());
    CHECK_FALSE(page.value("readOnly").toBool());
    CHECK(page.value("revision").toString() == revisionFor(looseId, "# Hi\n\nBody"));
    const auto byTitle = f.call("pages.get", {{"title", " Loose "}});
    CHECK(byTitle.result.value("page").toObject().value("pageId").toString() == looseId);

    // Revisions change with content and not otherwise.
    REQUIRE(f.store.savePageContentMarkdown(looseId, "# Hi\n\nBody 2"));
    CHECK(f.call("pages.get", {{"pageId", looseId}}).result.value("page").toObject().value("revision").toString() != page.value("revision").toString());

    const auto builtIn = f.call("pages.get", {{"pageId", "default-template-variables"}});
    REQUIRE(builtIn.ok);
    CHECK(builtIn.result.value("page").toObject().value("kind").toString() == "built-in");
    CHECK(builtIn.result.value("page").toObject().value("readOnly").toBool());

    const auto missing = f.call("pages.get", {{"pageId", "nope"}});
    CHECK(codeOf(missing) == "not-found");
    CHECK(missing.error.message == "Page not found: nope");
    CHECK(f.call("pages.get", {{"title", "Missing Title"}}).error.message == "Page not found by name: Missing Title");
    REQUIRE(f.call("pages.create", {{"title", "Twin"}}).ok);  // pages.create does not rename duplicate titles
    REQUIRE(f.call("pages.create", {{"title", "Twin"}}).ok);
    const auto ambiguous = f.call("pages.get", {{"title", "Twin"}});
    CHECK(codeOf(ambiguous) == "invalid-arguments");
    CHECK(ambiguous.error.details.value("reason").toString() == "ambiguous");
    CHECK(ambiguous.error.details.value("matches").toArray().size() == 2);

    // pages.export is exactly what `zinc note` prints.
    const auto md = f.call("pages.export", {{"pageId", looseId}});
    checkConforms(f, "pages.export", md);
    CHECK(md.result.value("content").toString() == "# Hi\n\nBody 2\n");
    CHECK(md.result.value("format").toString() == "markdown");
    const auto html = f.call("pages.export", {{"pageId", looseId}, {"format", "html"}});
    checkConforms(f, "pages.export", html);
    CHECK(html.result.value("content").toString().startsWith("<h1>Hi</h1>"));
    CHECK(html.result.value("revision").toString() == md.result.value("revision").toString());
    const auto emptyId = f.call("pages.create", {{"title", "Empty"}}).result.value("pageId").toString();
    CHECK(f.call("pages.export", {{"pageId", emptyId}}).result.value("content").toString().isEmpty());
}

TEST_CASE("application: structural operations", "[qml][application][write]") {
    Fixture f;
    const auto nb = f.call("notebooks.create", {{"name", "  Work "}});
    checkConforms(f, "notebooks.create", nb);
    CHECK(nb.result.value("durability").toString() == "persisted");
    const auto nbId = nb.result.value("notebookId").toString();
    CHECK(f.store.getNotebook(nbId).value("name").toString() == "Work");

    const auto parent = f.call("pages.create", {{"title", "Parent"}, {"notebookId", nbId}});
    const auto parentId = parent.result.value("pageId").toString();
    const auto child = f.call("pages.create", {{"title", "Child"}, {"parentPageId", parentId}});
    checkConforms(f, "pages.create", child);
    const auto childPage = f.call("pages.get", {{"pageId", child.result.value("pageId").toString()}}).result.value("page").toObject();
    CHECK(childPage.value("parentId").toString() == parentId);
    CHECK(childPage.value("depth").toInt() == 1);
    CHECK(childPage.value("notebookId").toString() == nbId);

    auto both = f.call("pages.create", {{"title", "X"}, {"parentPageId", parentId}, {"loose", true}});
    CHECK(codeOf(both) == "invalid-arguments");
    CHECK(both.error.message == "Use either --parent OR (--notebook/--loose), not both");
    auto noParent = f.call("pages.create", {{"title", "X"}, {"parentPageId", "ghost"}});
    CHECK(codeOf(noParent) == "not-found");
    CHECK(noParent.error.message == "Parent page not found: ghost");
    CHECK(f.call("pages.create", {{"title", "  "}}).error.message == "Page title is required");
    // A notebook id is not checked for existence in version 1.
    CHECK(f.call("pages.create", {{"title", "Orphan"}, {"notebookId", "no-such"}}).ok);

    // Deleting a page trashes its subtree.
    const auto del = f.call("pages.delete", {{"pageId", parentId}});
    checkConforms(f, "pages.delete", del);
    CHECK(codeOf(f.call("pages.get", {{"pageId", parentId}})) == "not-found");
    CHECK(codeOf(f.call("pages.get", {{"pageId", child.result.value("pageId").toString()}})) == "not-found");
    CHECK(codeOf(f.call("pages.delete", {{"pageId", parentId}})) == "not-found");
    CHECK(f.call("pages.delete", {{"pageId", " "}}).error.message == "Page id is required");

    // Built-in pages are read-only: same message as the CLI, structured reason.
    const auto builtIn = f.call("pages.delete", {{"pageId", "default-template-variables"}});
    CHECK(codeOf(builtIn) == "read-only");
    CHECK(builtIn.error.message == "Page delete did not persist");
    CHECK(builtIn.error.details.value("reason").toString() == "built-in");
    CHECK(f.call("pages.get", {{"pageId", "default-template-variables"}}).ok);

    // Notebook deletion keeps pages loose, or trashes them.
    const auto keep = f.call("notebooks.delete", {{"notebookId", nbId}});
    checkConforms(f, "notebooks.delete", keep);
    CHECK(f.store.getNotebook(nbId).isEmpty());
    CHECK(codeOf(f.call("notebooks.delete", {{"notebookId", nbId}})) == "not-found");
    CHECK(f.call("notebooks.delete", {{"notebookId", nbId}}).error.message == "Notebook not found: " + nbId);
    CHECK(f.call("notebooks.delete", {{"notebookId", ""}}).error.message == "Notebook id is required");
    const auto nb2 = f.call("notebooks.create", {{"name", "Two"}}).result.value("notebookId").toString();
    const auto doomed = f.call("pages.create", {{"title", "Doomed"}, {"notebookId", nb2}}).result.value("pageId").toString();
    CHECK(f.call("notebooks.delete", {{"notebookId", nb2}, {"deletePages", true}}).ok);
    CHECK(codeOf(f.call("pages.get", {{"pageId", doomed}})) == "not-found");
}

TEST_CASE("application: ids from another workspace never resolve", "[qml][application][isolation]") {
    // One DataStore per process at a time (they share a connection name), so workspace A is closed first.
    QTemporaryDir dir;
    QString inA, nbA;
    {
        Fixture a("a.db");
        inA = a.call("pages.create", {{"title", "Only in A"}}).result.value("pageId").toString();
        nbA = a.call("notebooks.create", {{"name", "A Notebook"}}).result.value("notebookId").toString();
        REQUIRE_FALSE(inA.isEmpty());
        CHECK(a.call("pages.get", {{"pageId", inA}}).ok);
    }
    Fixture b("b.db");
    CHECK(codeOf(b.call("pages.get", {{"pageId", inA}})) == "not-found");
    CHECK(codeOf(b.call("pages.export", {{"pageId", inA}})) == "not-found");
    CHECK(codeOf(b.call("pages.delete", {{"pageId", inA}})) == "not-found");
    CHECK(codeOf(b.call("notebooks.delete", {{"notebookId", nbA}})) == "not-found");
    CHECK(codeOf(b.call("pages.create", {{"title", "Child"}, {"parentPageId", inA}})) == "not-found");
    CHECK(codeOf(b.call("pages.get", {{"title", "Only in A"}})) == "not-found");
    // The dispatcher also refuses a request that pins another workspace's token.
    CHECK(codeOf(b.call("tree.get", {}, nullptr, "someone-elses-token")) == "workspace-unavailable");
}

TEST_CASE("application: limits", "[qml][application][limits]") {
    Fixture f;
    // A frame over 8 MiB is rejected before parsing.
    auto r = f.dispatcher.dispatch(QByteArray(limits::kMaxFrameBytes + 1, 'x'), f.ctx());
    CHECK(codeOf(r) == "limit-exceeded");
    CHECK(r.error.details.value("limit").toString() == "maxFrameBytes");
    CHECK(r.id.isNull());

    // A string over 4 MiB in params.
    const auto big = f.call("notebooks.create", {{"name", QString(limits::kMaxStringBytes + 1, 'x')}});
    CHECK(codeOf(big) == "limit-exceeded");
    CHECK(big.error.details.value("limit").toString() == "maxStringBytes");

    // A result with a string over 4 MiB: bounded callers get limit-exceeded and nothing is truncated;
    // unbounded callers (the legacy CLI) get the full text.
    const auto id = f.call("pages.create", {{"title", "Huge"}}).result.value("pageId").toString();
    const QString content(limits::kMaxStringBytes + 10, 'y');
    REQUIRE(f.store.savePageContentMarkdown(id, content));
    const auto bounded = f.call("pages.get", {{"pageId", id}});
    CHECK(codeOf(bounded) == "limit-exceeded");
    CHECK(bounded.error.details.value("actual").toInteger() > limits::kMaxStringBytes);
    const auto unboundedCtx = f.ctx(true);
    const auto unbounded = f.call("pages.get", {{"pageId", id}}, &unboundedCtx);
    REQUIRE(unbounded.ok);
    CHECK(unbounded.result.value("markdown").toString().size() == content.size());
    // Typed callers are never limited.
    CHECK(pagesGet(unboundedCtx, PageSelector{id, {}}).is_ok());

    // Title and identifier sizes.
    CHECK(codeOf(f.call("pages.create", {{"title", QString(1025, 't')}})) == "invalid-arguments");
    CHECK(codeOf(f.call("pages.get", {{"pageId", QString(129, 'i')}})) == "invalid-arguments");
    // A mutation that committed never turns into a limit error afterwards.
    CHECK(f.call("pages.create", {{"title", QString(1024, 't')}}).ok);
}

TEST_CASE("application: headless document adapter edits through DataStore", "[qml][application][document]") {
    Fixture f;
    const auto id = f.call("pages.create", {{"title", "Doc"}}).result.value("pageId").toString();
    auto ctx = f.ctx();
    auto adapter = ctx.services.documents->adapterFor(id, DocumentIntent::Write);
    REQUIRE(adapter.is_ok());
    auto doc = std::move(adapter).unwrap();
    const auto before = doc->read().unwrap();
    CHECK(before.markdown.isEmpty());
    CHECK(before.source == "saved");
    CHECK_FALSE(before.dirty);
    CHECK(before.revision == revisionFor(id, QString()));

    EditPlan plan;
    plan.markdown = "hello";
    Precondition pre;
    pre.expectedRevision = before.revision;
    const auto applied = doc->apply(plan, pre, {});
    REQUIRE(applied.is_ok());
    CHECK(applied.unwrap().durability == "persisted");
    CHECK(applied.unwrap().revision == revisionFor(id, "hello"));
    CHECK(f.store.getPageContentMarkdown(id) == "hello");
    CHECK(f.call("pages.get", {{"pageId", id}}).result.value("page").toObject().value("revision").toString() == applied.unwrap().revision);

    // The old revision is now stale and nothing is written.
    plan.markdown = "second";
    const auto stale = doc->apply(plan, pre, {});
    REQUIRE(stale.is_err());
    CHECK(stale.unwrap_err().code == ErrorCode::StaleTarget);
    CHECK(stale.unwrap_err().details.value("currentRevision").toString() == revisionFor(id, "hello"));
    CHECK(f.store.getPageContentMarkdown(id) == "hello");

    // A block insert needs a target handle; without one nothing changes.
    EditPlan insert;
    insert.kind = EditPlan::Kind::InsertBlocksAfterOrigin;
    insert.blocks.append(BlockSpec{"paragraph", "x", {}});
    CHECK(doc->apply(insert, {}, {}).unwrap_err().code == ErrorCode::InvalidArguments);
    CHECK(f.store.getPageContentMarkdown(id) == "hello");

    // Read-only and missing pages.
    auto builtIn = ctx.services.documents->adapterFor("default-template-variables", DocumentIntent::Write);
    REQUIRE(builtIn.is_ok());
    CHECK(builtIn.unwrap()->apply(plan, {}, {}).unwrap_err().code == ErrorCode::ReadOnly);
    CHECK(ctx.services.documents->adapterFor("missing", DocumentIntent::Read).unwrap_err().code == ErrorCode::NotFound);
}

TEST_CASE("application: every error code maps to the documented zinc api exit status", "[qml][application][exit-status]") {
    using EC = ErrorCode;
    const std::vector<std::pair<EC, int>> table{
        {EC::NotFound, 1}, {EC::ReadOnly, 1}, {EC::StaleTarget, 1}, {EC::DocumentBusy, 1}, {EC::SaveFailed, 1},
        {EC::Cancelled, 1}, {EC::DuplicateRequest, 1}, {EC::PermissionDenied, 1},
        {EC::InvalidRequest, 2}, {EC::InvalidArguments, 2}, {EC::UnsupportedVersion, 2}, {EC::UnsupportedOperation, 2}, {EC::LimitExceeded, 2},
        {EC::WorkspaceUnavailable, 3}, {EC::UiRequired, 3},
        {EC::InternalError, 4}};
    for (const auto& [code, status] : table) {
        INFO(codeString(code).toStdString());
        ResponseEnvelope r;
        r.ok = false;
        r.error = makeError(code, "x");
        CHECK(exitStatus(r) == status);
        CHECK(parseCode(codeString(code)) == code);
    }
    ResponseEnvelope ok;
    ok.ok = true;
    CHECK(exitStatus(ok) == 0);
    // A code this build does not know (from a newer owner) is a generic failure: 1, and the text survives.
    const auto parsed = parseResponse(QByteArray(R"({"apiVersion":1,"id":"a","ok":false,"error":{"code":"quota-exceeded","message":"m","details":{}}})"));
    REQUIRE(parsed);
    CHECK(exitStatus(*parsed) == 1);
    CHECK(parsed->error.details.value("unknownCode").toString() == "quota-exceeded");
}

#ifdef ZINC_SOURCE_DIR_PATH
TEST_CASE("application: the contract documents exactly the operations api.describe advertises", "[qml][application][describe][docs]") {
    Fixture f;
    QStringList advertised;
    for (const auto& value : f.call("api.describe").result.value("operations").toArray()) advertised << value.toObject().value("name").toString();
    advertised.sort();

    QFile doc(QStringLiteral(ZINC_SOURCE_DIR_PATH "/docs/application-api.md"));
    REQUIRE(doc.open(QIODevice::ReadOnly));
    const auto text = QString::fromUtf8(doc.readAll());
    // Section 12 has one "### 12.N `name`" heading per implemented operation; the reserved list names the rest.
    QStringList documented;
    auto it = QRegularExpression(QStringLiteral("^### 12\\.\\d+a? `([a-z]+(?:\\.[A-Za-z]+)+)`"), QRegularExpression::MultilineOption).globalMatch(text);
    while (it.hasNext()) documented << it.next().captured(1);
    documented.sort();
    CHECK(documented == advertised);

    const auto reservedAt = text.indexOf(QStringLiteral("### 12.10 Reserved"));
    REQUIRE(reservedAt > 0);
    const auto reserved = text.mid(reservedAt, text.indexOf(QStringLiteral("###"), reservedAt + 5) - reservedAt);
    for (const auto& name : advertised) CHECK_FALSE(reserved.contains(QLatin1Char('`') + name + QLatin1Char('`')));
}
#endif

TEST_CASE("application: request JSON can neither carry an origin nor widen capabilities", "[qml][application][authority]") {
    Fixture f;
    const auto raw = [&](const QJsonObject& req) {
        return f.dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), f.ctx());
    };
    // Unknown top-level fields are rejected, so an `origin`, `capabilities` or `caller` field cannot be smuggled in.
    for (const auto& field : {"origin", "capabilities", "caller", "unbounded", "context"}) {
        INFO(field);
        const auto r = raw({{"apiVersion", 1}, {"id", "x"}, {"method", "tree.get"}, {"params", QJsonObject{}}, {field, QJsonObject{{"pageId", "p"}}}});
        CHECK(codeOf(r) == "invalid-request");
    }
    // The same inside params.
    CHECK(codeOf(raw({{"apiVersion", 1}, {"id", "x"}, {"method", "blocks.insert"},
                      {"params", QJsonObject{{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}, {"pageId", "p1"}, {"blockHandle", "h"}}},
                                             {"blocks", QJsonArray{QJsonObject{{"type", "code"}, {"text", "x"}}}}}}})) == "invalid-arguments");
    // An origin target with no server-side origin is a permission problem, never a guess.
    CHECK(codeOf(raw({{"apiVersion", 1}, {"id", "x"}, {"method", "blocks.insert"},
                      {"params", QJsonObject{{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}},
                                             {"blocks", QJsonArray{QJsonObject{{"type", "code"}, {"text", "x"}}}}}}})) == "permission-denied");
    CHECK(codeOf(raw({{"apiVersion", 1}, {"id", "x"}, {"method", "context.get"}, {"params", QJsonObject{}}})) == "permission-denied");
}
