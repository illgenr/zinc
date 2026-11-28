// Declarative UI results (showDialog, updatePanel, setStatus, effects): strict parsing, limits,
// capability gating, dialog input and what the host does with them. Pure: no helper process.

#include "extensions/CommandRun.hpp"
#include "extensions/ExtensionProtocol.hpp"
#include "extensions/UiSchema.hpp"

#include <QJsonArray>
#include <QJsonDocument>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

namespace {

QByteArray response(const QJsonObject& result) {
    return QJsonDocument(QJsonObject{{"protocol", 1}, {"ok", true}, {"result", result}})
        .toJson(QJsonDocument::Compact);
}

QJsonObject text(const QString& s) { return {{"type", "text"}, {"text", s}}; }
QJsonObject input(const QString& id, const QString& label = "Label") {
    return {{"type", "input"}, {"id", id}, {"label", label}};
}

QJsonObject dialog(const QJsonArray& elements, const QJsonArray& buttons = {QJsonObject{{"id", "ok"}, {"label", "OK"}}}) {
    return {{"kind", "showDialog"}, {"title", "Title"}, {"elements", elements}, {"buttons", buttons}};
}

QJsonObject panel(const QJsonArray& content, const QString& id = "side") {
    return {{"kind", "updatePanel"}, {"panel", id}, {"content", content}};
}

QJsonObject status(const QString& item, const QString& t) {
    return {{"kind", "setStatus"}, {"item", item}, {"text", t}};
}

const QStringList kAllUi{kCapUiDialog, kCapUiPanel, kCapUiStatusBar};

RunOutcome parse(const QJsonObject& result, const QStringList& caps = kAllUi) {
    return parseResponse(response(result), caps);
}

void checkRejected(const RunOutcome& outcome, const QString& code) {
    REQUIRE_FALSE(outcome.ok());
    REQUIRE(outcome.error.has_value());
    CHECK(outcome.error->code == code);
}

CommandSpec uiSpec(const QStringList& caps = kAllUi) {
    CommandSpec s;
    s.packageId = "org.example.ui-demo";
    s.commandId = "go";
    s.title = "Go";
    s.capabilities = caps;
    s.panelIds = {"side"};
    s.statusIds = {"count"};
    s.commandIds = {"go", "other"};
    return s;
}

CommandTarget target() {
    CommandTarget t;
    t.pageId = "p";
    t.editable = true;
    return t;
}

}  // namespace

TEST_CASE("showDialog results parse with every element kind", "[extensions][ui-results]") {
    const QJsonObject d = dialog(
        {text("Hello"), input("name", "Name"),
         QJsonObject{{"type", "input"}, {"id", "notes"}, {"label", "Notes"}, {"default", "x"}, {"multiline", true}},
         QJsonObject{{"type", "choice"}, {"id", "mode"}, {"label", "Mode"}, {"options", QJsonArray{"a", "b"}}},
         QJsonObject{{"type", "checkbox"}, {"id", "on"}, {"label", "On"}, {"default", true}}},
        {QJsonObject{{"id", "go"}, {"label", "Go"}}, QJsonObject{{"id", "alt"}, {"label", "Alt"}}});
    const RunOutcome outcome = parse(d);
    REQUIRE(outcome.ok());
    CHECK(outcome.result->kind == ResultKind::ShowDialog);
    CHECK(outcome.result->payload == d);
    CHECK(resultKindName(ResultKind::ShowDialog) == "showDialog");
}

TEST_CASE("showDialog results are rejected when malformed", "[extensions][ui-results]") {
    const auto bad = [](const QJsonObject& d) { checkRejected(parse(d), codes::kMalformedResult); };
    bad(dialog({text("x")}, {}));                              // needs a button
    bad(dialog({QJsonObject{{"type", "html"}, {"text", "<b>"}}}));  // unknown element kind
    bad(dialog({QJsonObject{{"type", "text"}, {"text", "x"}, {"onClick", "x"}}}));  // unknown field
    bad(dialog({QJsonObject{{"type", "text"}, {"text", 5}}}));  // wrong type
    bad(dialog({input("a"), input("a")}));                      // duplicate id
    bad(dialog({input("Bad Id")}));                             // invalid id
    bad(dialog({QJsonObject{{"type", "choice"}, {"id", "c"}, {"label", "C"}, {"options", QJsonArray{}}}}));
    bad(dialog({QJsonObject{{"type", "choice"}, {"id", "c"}, {"label", "C"}, {"options", QJsonArray{"a"}}, {"default", "z"}}}));
    bad(dialog({QJsonObject{{"type", "checkbox"}, {"id", "c"}, {"label", "C"}, {"default", "yes"}}}));
    bad(dialog({text("x")}, {QJsonObject{{"id", "a"}, {"label", "A"}}, QJsonObject{{"id", "a"}, {"label", "B"}}}));
    bad(dialog({text("x")}, {QJsonObject{{"id", "a"}, {"label", "A"}, {"x", 1}}}));
    QJsonArray tooMany;
    for (int i = 0; i < limits::kMaxDialogElements + 1; ++i) tooMany.append(text("x"));
    bad(dialog(tooMany));
    bad(dialog({text(QString(limits::kMaxUiTextBytes + 1, 'x'))}));
    QJsonObject extra = dialog({text("x")});
    extra["onSubmit"] = "x";
    bad(extra);
    QJsonObject noTitle = dialog({text("x")});
    noTitle.remove("title");
    bad(noTitle);
}

TEST_CASE("an empty dialog body is allowed if it has a button", "[extensions][ui-results]") {
    // A confirmation: title and buttons only.
    CHECK(parse(dialog({text("Sure?")})).ok());
}

TEST_CASE("updatePanel results parse and validate every content element", "[extensions][ui-results]") {
    const QJsonObject p = panel(
        {QJsonObject{{"type", "heading"}, {"text", "Stats"}},
         text("Plain <b>text</b>"),
         QJsonObject{{"type", "list"}, {"items", QJsonArray{"one", "two"}}},
         QJsonObject{{"type", "table"}, {"columns", QJsonArray{"A", "B"}},
                     {"rows", QJsonArray{QJsonArray{"1", "2"}, QJsonArray{"3", "4"}}}},
         QJsonObject{{"type", "code"}, {"text", "(+ 1 2)"}},
         QJsonObject{{"type", "button"}, {"label", "Again"}, {"command", "go"}}});
    const RunOutcome outcome = parse(p);
    REQUIRE(outcome.ok());
    CHECK(outcome.result->kind == ResultKind::UpdatePanel);
    CHECK(outcome.result->payload == p);

    CHECK(parse(panel({})).ok());  // clears the panel
    const auto bad = [](const QJsonObject& r) { checkRejected(parse(r), codes::kMalformedResult); };
    bad(panel({QJsonObject{{"type", "table"}, {"columns", QJsonArray{"A", "B"}}, {"rows", QJsonArray{QJsonArray{"1"}}}}}));  // ragged
    bad(panel({QJsonObject{{"type", "table"}, {"columns", QJsonArray{}}, {"rows", QJsonArray{}}}}));
    bad(panel({QJsonObject{{"type", "list"}, {"items", QJsonArray{1}}}}));
    bad(panel({QJsonObject{{"type", "button"}, {"label", "x"}, {"command", "Not Valid"}}}));
    bad(panel({QJsonObject{{"type", "button"}, {"label", "x"}}}));
    bad(panel({QJsonObject{{"type", "link"}, {"url", "https://x.test"}}}));
    bad(panel({QJsonObject{{"type", "image"}, {"src", "x.png"}}}));
    bad(panel({input("a")}));  // inputs belong to dialogs
    bad(panel({text("x")}, "Bad Id"));
    QJsonObject noContent = panel({});
    noContent.remove("content");
    bad(noContent);

    QJsonArray manyRows;
    for (int i = 0; i < limits::kMaxTableRows + 1; ++i) manyRows.append(QJsonArray{"x"});
    bad(panel({QJsonObject{{"type", "table"}, {"columns", QJsonArray{"A"}}, {"rows", manyRows}}}));
    QJsonArray manyCols;
    for (int i = 0; i < limits::kMaxTableColumns + 1; ++i) manyCols.append("c");
    bad(panel({QJsonObject{{"type", "table"}, {"columns", manyCols}, {"rows", QJsonArray{}}}}));
    bad(panel({QJsonObject{{"type", "table"}, {"columns", QJsonArray{"A"}},
                           {"rows", QJsonArray{QJsonArray{QString(limits::kMaxUiCellBytes + 1, 'x')}}}}}));
    QJsonArray manyElements;
    for (int i = 0; i < limits::kMaxPanelElements + 1; ++i) manyElements.append(text("x"));
    bad(panel(manyElements));
}

TEST_CASE("total UI result size is bounded", "[extensions][ui-results]") {
    QJsonArray big;
    for (int i = 0; i < 20; ++i) big.append(QJsonObject{{"type", "code"}, {"text", QString(limits::kMaxUiTextBytes, 'x')}});
    checkRejected(parse(panel(big)), codes::kMalformedResult);
}

TEST_CASE("setStatus results parse and are length-limited", "[extensions][ui-results]") {
    const RunOutcome outcome = parse(status("count", "12 words"));
    REQUIRE(outcome.ok());
    CHECK(outcome.result->kind == ResultKind::SetStatus);
    CHECK(outcome.result->payload == status("count", "12 words"));
    checkRejected(parse(status("count", QString(limits::kMaxStatusTextBytes + 1, 'x'))), codes::kMalformedResult);
    checkRejected(parse(status("Bad Id", "x")), codes::kMalformedResult);
    checkRejected(parse(QJsonObject{{"kind", "setStatus"}, {"item", "count"}}), codes::kMalformedResult);
}

TEST_CASE("every UI result needs its capability", "[extensions][ui-results][capabilities]") {
    checkRejected(parse(dialog({text("x")}), {kCapUiPanel, kCapUiStatusBar}), codes::kUnauthorizedResult);
    checkRejected(parse(panel({}), {kCapUiDialog, kCapUiStatusBar}), codes::kUnauthorizedResult);
    checkRejected(parse(status("count", "x"), {kCapUiDialog, kCapUiPanel}), codes::kUnauthorizedResult);
    checkRejected(parse(status("count", "x"), {}), codes::kUnauthorizedResult);
    // Toolbar and context-menu capabilities only gate contributions, not result kinds.
    checkRejected(parse(status("count", "x"), {kCapUiToolbar, kCapUiContextMenu}), codes::kUnauthorizedResult);
}

TEST_CASE("an effects result carries a bounded list of effects", "[extensions][ui-results][effects]") {
    const QJsonObject effects{{"kind", "effects"},
                              {"effects", QJsonArray{panel({text("x")}), status("count", "1"),
                                                     QJsonObject{{"kind", "message"}, {"text", "done"}}}}};
    const RunOutcome outcome = parse(effects, kAllUi);
    REQUIRE(outcome.ok());
    CHECK(outcome.result->kind == ResultKind::Effects);
    const QList<CommandResult> parts = resultParts(*outcome.result);
    REQUIRE(parts.size() == 3);
    CHECK(parts[0].kind == ResultKind::UpdatePanel);
    CHECK(parts[1].kind == ResultKind::SetStatus);
    CHECK(parts[2].kind == ResultKind::Message);
    CHECK(parts[2].text == "done");

    // A plain result is its own single part.
    CHECK(resultParts(*parse(status("count", "1")).result).size() == 1);

    // One unauthorized effect rejects the whole result.
    checkRejected(parse(effects, {kCapUiPanel, kCapUiDialog}), codes::kUnauthorizedResult);
    // Nesting, dialogs, duplicates, empty and oversize lists are malformed.
    const auto wrap = [](const QJsonArray& list) { return QJsonObject{{"kind", "effects"}, {"effects", list}}; };
    checkRejected(parse(wrap({})), codes::kMalformedResult);
    checkRejected(parse(wrap({wrap({status("count", "1")})})), codes::kMalformedResult);
    checkRejected(parse(wrap({dialog({text("x")})})), codes::kMalformedResult);
    checkRejected(parse(wrap({QJsonObject{{"kind", "message"}, {"text", "a"}}, QJsonObject{{"kind", "message"}, {"text", "b"}}})),
                  codes::kMalformedResult);
    QJsonArray many;
    for (int i = 0; i < limits::kMaxEffects + 1; ++i) many.append(status("count", "x"));
    checkRejected(parse(wrap(many)), codes::kMalformedResult);
    // replaceSelection inside effects still needs selection.replace.
    const QJsonObject withReplace = wrap({QJsonObject{{"kind", "replaceSelection"}, {"text", "x"}}, status("count", "1")});
    checkRejected(parse(withReplace, kAllUi), codes::kUnauthorizedResult);
    CHECK(parse(withReplace, {kCapSelectionReplace, kCapUiStatusBar}).ok());
}

TEST_CASE("dialog input is built only from what the dialog showed", "[extensions][ui-results][dialog-input]") {
    const QJsonObject d = dialog(
        {input("name"), QJsonObject{{"type", "choice"}, {"id", "mode"}, {"label", "M"}, {"options", QJsonArray{"a", "b"}}},
         QJsonObject{{"type", "checkbox"}, {"id", "on"}, {"label", "O"}},
         QJsonObject{{"type", "input"}, {"id", "pre"}, {"label", "P"}, {"default", "dflt"}}},
        {QJsonObject{{"id", "go"}, {"label", "Go"}}});
    const auto built = buildDialogInput(d, "go",
                                        QJsonObject{{"name", "Ann"}, {"mode", "b"}, {"on", true}, {"stray", "x"}});
    REQUIRE(built.is_ok());
    CHECK(built.unwrap()
          == QJsonObject{{"button", "go"},
                         {"values", QJsonObject{{"name", "Ann"}, {"mode", "b"}, {"on", true}, {"pre", "dflt"}}}});

    CHECK(buildDialogInput(d, "nope", {}).is_err());                                   // unknown button
    CHECK(buildDialogInput(d, "go", QJsonObject{{"mode", "zzz"}}).is_err());            // not an option
    CHECK(buildDialogInput(d, "go", QJsonObject{{"name", 5}}).is_err());                // wrong type
    CHECK(buildDialogInput(d, "go", QJsonObject{{"on", "yes"}}).is_err());
    CHECK(buildDialogInput(d, "go", QJsonObject{{"name", QString(limits::kMaxUiTextBytes + 1, 'x')}}).is_err());
    // Missing values fall back to defaults (first option, unchecked, empty).
    const auto defaults = buildDialogInput(d, "go", {});
    REQUIRE(defaults.is_ok());
    CHECK(defaults.unwrap().value("values").toObject().value("mode") == "a");
    CHECK(defaults.unwrap().value("values").toObject().value("on") == false);
    CHECK(defaults.unwrap().value("values").toObject().value("name") == "");
}

TEST_CASE("command input carries the dialog answer only when given", "[extensions][ui-results][dialog-input]") {
    CHECK_FALSE(buildCommandInput("go", {}, "sel").contains("dialog"));
    const QJsonObject answer{{"button", "go"}, {"values", QJsonObject{{"name", "Ann"}}}};
    const QJsonObject input = buildCommandInput("go", {kCapSelectionRead}, "sel", answer);
    CHECK(input.value("dialog").toObject() == answer);
    CHECK(input.value("selection") == "sel");
}

TEST_CASE("the host checks panels, status items and button commands against the package",
          "[extensions][ui-results][command-run]") {
    const auto outcomeOf = [](const QJsonObject& result, const QStringList& caps = kAllUi) {
        return parse(result, caps);
    };
    // Own panel and item: applied.
    const auto okPanel = decideAll(outcomeOf(panel({text("x")})), uiSpec(), target());
    REQUIRE(okPanel.size() == 1);
    CHECK(okPanel[0].kind == DispositionKind::UpdatePanel);
    CHECK(okPanel[0].payload.value("panel") == "side");
    const auto okStatus = decideAll(outcomeOf(status("count", "9")), uiSpec(), target());
    REQUIRE(okStatus.size() == 1);
    CHECK(okStatus[0].kind == DispositionKind::SetStatus);
    const auto dlg = decideAll(outcomeOf(dialog({text("x")})), uiSpec(), target());
    REQUIRE(dlg.size() == 1);
    CHECK(dlg[0].kind == DispositionKind::ShowDialog);

    // A panel or item the package did not declare, or a button for another package's command.
    for (const QJsonObject& r : {panel({}, "elsewhere"), status("nope", "x"),
                                 panel({QJsonObject{{"type", "button"}, {"label", "x"}, {"command", "missing"}}})}) {
        const auto out = decideAll(outcomeOf(r), uiSpec(), target());
        REQUIRE(out.size() == 1);
        CHECK(out[0].kind == DispositionKind::Failed);
        CHECK(out[0].code == codes::kUnauthorizedResult);
    }

    // Effects are all-or-nothing.
    const QJsonObject mixed{{"kind", "effects"}, {"effects", QJsonArray{status("count", "1"), panel({}, "elsewhere")}}};
    const auto bad = decideAll(outcomeOf(mixed), uiSpec(), target());
    REQUIRE(bad.size() == 1);
    CHECK(bad[0].kind == DispositionKind::Failed);
    const QJsonObject good{{"kind", "effects"}, {"effects", QJsonArray{status("count", "1"), panel({text("x")})}}};
    CHECK(decideAll(outcomeOf(good), uiSpec(), target()).size() == 2);

    // decideOutcome still answers with the first disposition.
    CHECK(decideOutcome(outcomeOf(status("count", "1")), uiSpec(), target()).kind == DispositionKind::SetStatus);
}
