// Saved REPL scripts: Markdown form and the Scripts notebook.

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

#include "ui/DataStore.hpp"
#include "ui/ReplScriptMarkdown.hpp"
#include "ui/ReplScriptStore.hpp"

using namespace zinc::ui;
namespace store_api = zinc::ui::repl_script_store;

TEST_CASE("REPL script Markdown round trips", "[repl-script][repl-script-markdown]") {
    for (const QString& fence : {QStringLiteral("zinc-repl"), QStringLiteral("zinc-repl-gambit"),
                                 QStringLiteral("zinc-repl:acme/python")}) {
        for (const QString& text : {QString(), QStringLiteral("(+ 1 2)"), QStringLiteral("a\n"),
                                    QStringLiteral("a\n\n\nb"), QStringLiteral("  indented\n    more"),
                                    QStringLiteral("x = '''```'''\n```python\nprint(1)\n```\n````\ny")}) {
            INFO(fence.toStdString() << " / " << text.toStdString());
            const auto doc = parseReplScriptMarkdown(buildReplScriptMarkdown(fence, text));
            CHECK(doc.hasFence);
            CHECK(doc.fence == fence);
            CHECK(doc.text == text);
        }
    }
}

TEST_CASE("REPL script Markdown fence is longer than any backtick run", "[repl-script][repl-script-markdown]") {
    CHECK(buildReplScriptMarkdown("zinc-repl", "x").startsWith("```zinc-repl\n"));
    CHECK(buildReplScriptMarkdown("zinc-repl", "a ``` b").startsWith("````zinc-repl\n"));
    CHECK(buildReplScriptMarkdown("zinc-repl", "`````").startsWith("``````zinc-repl\n"));
}

TEST_CASE("REPL script Markdown parsing picks the first fenced block", "[repl-script][repl-script-markdown]") {
    const auto doc = parseReplScriptMarkdown("Intro\n\n```zinc-repl-gambit\n(first)\n```\n\n```python\nsecond\n```\n");
    CHECK(doc.hasFence);
    CHECK(doc.fence == "zinc-repl-gambit");
    CHECK(doc.text == "(first)");

    const auto crlf = parseReplScriptMarkdown("```zinc-repl\r\n(a)\r\n(b)\r\n```\r\n");
    CHECK(crlf.text == "(a)\n(b)");

    const auto unclosed = parseReplScriptMarkdown("```zinc-repl\n(a)\n");
    CHECK(unclosed.hasFence);
    CHECK(unclosed.text == "(a)");

    const auto bare = parseReplScriptMarkdown("```\nno info\n```");
    CHECK(bare.hasFence);
    CHECK(bare.fence.isEmpty());
    CHECK(bare.text == "no info");
}

TEST_CASE("REPL script Markdown without a fence loads whole", "[repl-script][repl-script-markdown]") {
    const auto doc = parseReplScriptMarkdown("just text\nwith `inline` code");
    CHECK_FALSE(doc.hasFence);
    CHECK(doc.fence.isEmpty());
    CHECK(doc.text == "just text\nwith `inline` code");
}

TEST_CASE("DataStore: the Scripts notebook is created lazily and stays one", "[repl-script][datastore]") {
    DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    CHECK(store.scriptsNotebookId().isEmpty());
    CHECK(store_api::listScripts(store).isEmpty());

    QSignalSpy notebooks(&store, &DataStore::notebooksChanged);
    const auto id = store.ensureScriptsNotebook();
    REQUIRE_FALSE(id.isEmpty());
    CHECK(id == "00000000-0000-0000-0000-000000000003");
    CHECK(notebooks.count() == 1);
    CHECK(store.ensureScriptsNotebook() == id);
    CHECK(store.scriptsNotebookId() == id);
    CHECK(notebooks.count() == 1);

    int named = 0;
    for (const auto& nb : store.getAllNotebooks()) named += nb.toMap().value("name").toString() == "Scripts";
    CHECK(named == 1);

    // A notebook of that name that arrived by sync (another ID) is reused, not duplicated.
    DataStore other;
    REQUIRE(other.initialize());
    REQUIRE(other.resetDatabase());
    const auto foreign = other.createNotebook("Scripts");
    REQUIRE_FALSE(foreign.isEmpty());
    CHECK(other.ensureScriptsNotebook() == foreign);
}

TEST_CASE("Saved scripts are pages of the Scripts notebook", "[repl-script][datastore]") {
    DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    CHECK_FALSE(store_api::saveScript(store, "   ", "zinc-repl", "x").value("ok").toBool());
    CHECK(store.scriptsNotebookId().isEmpty());  // a rejected name creates nothing

    const auto first = store_api::saveScript(store, "  Hello   world ", "zinc-repl", "(display 1)");
    REQUIRE(first.value("ok").toBool());
    CHECK(first.value("name").toString() == "Hello world");
    const auto pageId = first.value("pageId").toString();
    REQUIRE_FALSE(pageId.isEmpty());

    const auto page = store.getPage(pageId);
    CHECK(page.value("notebookId").toString() == store.scriptsNotebookId());
    CHECK(page.value("title").toString() == "Hello world");
    CHECK(page.value("contentMarkdown").toString() == "```zinc-repl\n(display 1)\n```\n");

    // Same name again: refused until the caller names the page to replace.
    const auto clash = store_api::saveScript(store, "hello WORLD", "zinc-repl-gambit", "(two)");
    CHECK_FALSE(clash.value("ok").toBool());
    CHECK(clash.value("exists").toBool());
    CHECK(clash.value("pageId").toString() == pageId);
    CHECK(store_api::listScripts(store).size() == 1);

    QSignalSpy changed(&store, &DataStore::pageContentChanged);
    const auto replaced = store_api::saveScript(store, "Hello world", "zinc-repl-gambit", "(two)", pageId);
    REQUIRE(replaced.value("ok").toBool());
    CHECK(replaced.value("pageId").toString() == pageId);
    CHECK(changed.count() == 1);  // open editors refresh through the normal save path
    CHECK(store_api::listScripts(store).size() == 1);

    store_api::saveScript(store, "alpha", "zinc-repl:acme/python", "print(1)");
    const auto list = store_api::listScripts(store);
    REQUIRE(list.size() == 2);
    CHECK(list.at(0).toMap().value("name").toString() == "alpha");
    CHECK(list.at(0).toMap().value("fence").toString() == "zinc-repl:acme/python");
    CHECK(list.at(1).toMap().value("fence").toString() == "zinc-repl-gambit");

    const auto loaded = store_api::loadScript(store, pageId);
    REQUIRE(loaded.value("ok").toBool());
    CHECK(loaded.value("text").toString() == "(two)");
    CHECK(loaded.value("fence").toString() == "zinc-repl-gambit");
    CHECK(loaded.value("name").toString() == "Hello world");

    // Pages outside the notebook never load or delete through this API.
    const auto outside = store.createPage("Other", "", store.defaultNotebookId(), 0, 0);
    REQUIRE_FALSE(outside.isEmpty());
    CHECK_FALSE(store_api::loadScript(store, outside).value("ok").toBool());
    CHECK_FALSE(store_api::deleteScript(store, outside).value("ok").toBool());
    CHECK_FALSE(store.getPage(outside).isEmpty());

    // Delete goes to the trash.
    REQUIRE(store_api::deleteScript(store, pageId).value("ok").toBool());
    CHECK(store.getPage(pageId).isEmpty());
    bool trashed = false;
    for (const auto& t : store.trashedPages()) trashed = trashed || t.toMap().value("pageId").toString() == pageId;
    CHECK(trashed);
    CHECK(store_api::listScripts(store).size() == 1);
    CHECK_FALSE(store_api::loadScript(store, pageId).value("ok").toBool());

    // Saving to a deleted script reports it as missing so the caller can ask for a name.
    const auto gone = store_api::saveScript(store, "Hello world", "zinc-repl", "x", pageId);
    CHECK_FALSE(gone.value("ok").toBool());
    CHECK(gone.value("missing").toBool());
}

TEST_CASE("A page without a fence loads as a whole script", "[repl-script][datastore]") {
    DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto saved = store_api::saveScript(store, "plain", "zinc-repl", "x");
    REQUIRE(saved.value("ok").toBool());
    const auto id = saved.value("pageId").toString();
    REQUIRE(store.savePageContentMarkdown(id, "(just text)"));
    const auto loaded = store_api::loadScript(store, id);
    CHECK(loaded.value("text").toString() == "(just text)");
    CHECK(loaded.value("fence").toString().isEmpty());
}
