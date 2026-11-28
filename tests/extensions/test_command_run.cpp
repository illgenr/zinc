// Pure helpers behind "run an extension command from a menu" (src/extensions/CommandRun.hpp).

#include "extensions/CommandRun.hpp"
#include "extensions/ExtensionHostClient.hpp"
#include "fixtures.hpp"

#include <QEventLoop>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

CommandSpec spec(const QStringList& capabilities,
                 SchemeRuntimeKind runtime = SchemeRuntimeKind::Biwa) {
    CommandSpec s;
    s.packageId = "org.example.sort-lines";
    s.packageName = "Line tools";
    s.commandId = "sort";
    s.title = "Sort selected lines";
    s.entry = "main.scm";
    s.capabilities = capabilities;
    s.runtime = runtime;
    return s;
}

CommandTarget target(const QString& text = "b\na") {
    CommandTarget t;
    t.pageId = "p1";
    t.anchorId = "blk";
    t.text = text;
    t.start = 3;
    t.end = 3 + static_cast<int>(text.size());
    t.editable = true;
    t.generation = 7;
    return t;
}

LiveTarget liveFor(const CommandTarget& t) {
    return {t.pageId, t.anchorId, t.text, t.start, t.editable, t.generation};
}

RunOutcome okOutcome(ResultKind kind, const QString& text) {
    RunOutcome o;
    o.result = CommandResult{kind, text};
    return o;
}

}  // namespace

TEST_CASE("buildCommandRequest sends the selection only with selection.read", "[extensions][command-run]") {
    const auto withRead = buildCommandRequest(spec({kCapSelectionRead}), "src", "hello");
    CHECK(withRead.input.value("selection").toString() == "hello");
    CHECK(withRead.input.value("command").toString() == "sort");
    CHECK(withRead.packageId == "org.example.sort-lines");
    CHECK(withRead.entry == "main.scm");
    CHECK(withRead.source == "src");
    CHECK(withRead.capabilities == QStringList{kCapSelectionRead});

    const auto without = buildCommandRequest(spec({}), "src", "secret");
    CHECK_FALSE(without.input.contains("selection"));
    // selection.replace alone does not grant reading.
    CHECK_FALSE(buildCommandRequest(spec({kCapSelectionReplace}), "s", "secret")
                    .input.contains("selection"));
}

TEST_CASE("buildCommandRequest picks the deadline and init file per runtime", "[extensions][command-run]") {
    const auto biwa = buildCommandRequest(spec({}), "s", "", "/cfg/init.scm");
    CHECK(biwa.timeoutMs == limits::kDefaultTimeoutMs);
    CHECK(biwa.initPath.isEmpty());  // the Biwa helper has no init file
    const auto gambit = buildCommandRequest(spec({}, SchemeRuntimeKind::Gambit), "s", "", "/cfg/init.scm");
    CHECK(gambit.timeoutMs == 10000);
    CHECK(gambit.initPath == "/cfg/init.scm");
}

TEST_CASE("checkTarget accepts an unchanged target", "[extensions][command-run]") {
    const auto t = target();
    CHECK(checkTarget(t, liveFor(t)) == StaleReason::Fresh);
}

TEST_CASE("checkTarget rejects every change that could misplace an edit", "[extensions][command-run]") {
    const auto t = target();
    auto live = liveFor(t);
    live.pageId = "p2";
    CHECK(checkTarget(t, live) == StaleReason::PageChanged);

    live = liveFor(t);
    live.generation = 8;
    CHECK(checkTarget(t, live) == StaleReason::EditorReloaded);

    live = liveFor(t);
    live.editable = false;
    CHECK(checkTarget(t, live) == StaleReason::NotWritable);

    live = liveFor(t);
    live.textAtRange = "b\nz";
    CHECK(checkTarget(t, live) == StaleReason::SelectionChanged);

    live = liveFor(t);
    live.anchorId = "other-block";
    CHECK(checkTarget(t, live) == StaleReason::SelectionChanged);
}

TEST_CASE("checkTarget requires a caret not to move", "[extensions][command-run]") {
    const auto caret = target("");
    auto live = liveFor(caret);
    CHECK(checkTarget(caret, live) == StaleReason::Fresh);
    live.selectionStart = caret.start + 1;
    CHECK(checkTarget(caret, live) == StaleReason::SelectionChanged);
    // A non-empty selection may be re-selected elsewhere as long as its text is unchanged.
    const auto t = target();
    live = liveFor(t);
    live.selectionStart = 0;
    CHECK(checkTarget(t, live) == StaleReason::Fresh);
}

TEST_CASE("decideOutcome maps results to dispositions", "[extensions][command-run]") {
    const auto sort = spec({kCapSelectionRead, kCapSelectionReplace});
    CHECK(decideOutcome(okOutcome(ResultKind::Message, "3 words"), sort, target())
          == Disposition{DispositionKind::ShowMessage, "3 words", {}, {}});
    CHECK(decideOutcome(okOutcome(ResultKind::ReplaceSelection, "a\nb"), sort, target())
          == Disposition{DispositionKind::ApplyReplace, "a\nb", {}, {}});
}

TEST_CASE("decideOutcome refuses a replacement without the capability or a writable target",
          "[extensions][command-run]") {
    const auto readOnlyCommand = spec({kCapSelectionRead});
    const auto d = decideOutcome(okOutcome(ResultKind::ReplaceSelection, "x"), readOnlyCommand, target());
    CHECK(d.kind == DispositionKind::Failed);
    CHECK(d.code == codes::kUnauthorizedResult);
    CHECK(d.text.isEmpty());

    auto readOnlyPage = target();
    readOnlyPage.editable = false;
    const auto e = decideOutcome(okOutcome(ResultKind::ReplaceSelection, "x"),
                                 spec({kCapSelectionRead, kCapSelectionReplace}), readOnlyPage);
    CHECK(e.kind == DispositionKind::Failed);
    CHECK(e.code == codes::kUnauthorizedResult);
    // A message is fine on a read-only page.
    CHECK(decideOutcome(okOutcome(ResultKind::Message, "ok"), readOnlyCommand, readOnlyPage).kind
          == DispositionKind::ShowMessage);
}

TEST_CASE("decideOutcome drops cancellations and reports errors with zero effects",
          "[extensions][command-run]") {
    const auto s = spec({kCapSelectionRead});
    CHECK(decideOutcome(failure(codes::kCancelled, "x"), s, target()).kind == DispositionKind::Dropped);
    for (const QString& code : {codes::kTimeout, codes::kSchemeError, codes::kHelperFailed,
                                codes::kMalformedResult, codes::kUnauthorizedResult}) {
        const auto d = decideOutcome(failure(code, "boom"), s, target());
        CHECK(d.kind == DispositionKind::Failed);
        CHECK(d.code == code);
        CHECK(d.detail == "boom");
        CHECK(d.text.isEmpty());
    }
}

namespace {
RunOutcome runFixture(const QString& package, const QString& command, const QString& selection) {
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    CommandSpec s;
    const auto manifest = parseManifest(readFixture(package + "/manifest.json"));
    REQUIRE(manifest.is_ok());
    const Manifest& m = manifest.unwrap();
    s.packageId = m.id;
    s.entry = m.entry;
    s.commandId = command;
    for (const auto& c : m.commands) if (c.id == command) s.capabilities = c.capabilities;
    const auto request = buildCommandRequest(
        s, QString::fromUtf8(readFixture(package + "/" + m.entry)), selection);
    std::optional<RunOutcome> outcome;
    QEventLoop loop;
    client.run(request, [&](const RunOutcome& o) { outcome = o; loop.quit(); });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!outcome) loop.exec();
    REQUIRE(outcome.has_value());
    return *outcome;
}
}  // namespace

TEST_CASE("the reference packages produce the expected dispositions", "[extensions][command-run][host]") {
    const auto sort = spec({kCapSelectionRead, kCapSelectionReplace});
    const auto sorted = decideOutcome(runFixture("packages/sort-lines", "sort", "pear\napple"), sort,
                                      target("pear\napple"));
    CHECK(sorted.kind == DispositionKind::ApplyReplace);
    CHECK(sorted.text == "apple\npear");

    const auto counted = decideOutcome(runFixture("packages/word-count", "count", "two words"),
                                       spec({kCapSelectionRead}), target("two words"));
    CHECK(counted.kind == DispositionKind::ShowMessage);
    CHECK_FALSE(counted.text.isEmpty());
}
