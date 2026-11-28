// Static Scheme catalogues (plan/language-providers.md, milestone 4): the Biwa names come from
// the runtime's own table, the Gambit ones from its manual plus R7RS signatures.

#include "extensions/SchemeCatalogue.hpp"

#include <QFile>
#include <QRegularExpression>
#include <QSet>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

namespace {

bool contains(const QList<CatalogueEntry>& entries, const QString& name) {
    return std::any_of(entries.cbegin(), entries.cend(),
                       [&](const CatalogueEntry& e) { return e.name == name; });
}

QStringList labels(const QList<CompletionItem>& items) {
    QStringList out;
    for (const auto& i : items) out << i.label;
    return out;
}

}  // namespace

TEST_CASE("the group table is parsed from JavaScript string concatenation", "[assist][catalogue]") {
    const QString js = QStringLiteral(R"(
const X = 1;
const ZINC_CORE_GROUPS = [
  ["Syntax",
   "define begin "
   + "quote lambda"],
  ["Equality", "eq? equal?"],
].map(function (group) { return group; });
)");
    const auto groups = parseBiwaCoreGroups(js);
    REQUIRE(groups.size() == 2);
    CHECK(groups[0].title == "Syntax");
    CHECK(groups[0].names == QStringList{"define", "begin", "quote", "lambda"});
    CHECK(groups[1].names == QStringList{"eq?", "equal?"});
    CHECK(parseBiwaCoreGroups("nothing here").isEmpty());
    CHECK(parseBiwaCoreGroups("const ZINC_CORE_GROUPS = [ [\"A\", 5] ]").isEmpty());
}

TEST_CASE("the Biwa catalogue lists exactly the names the runtime allows", "[assist][catalogue]") {
    QFile file(QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/../../../src/extensions/runtime/zinc_scheme_bootstrap.js"));
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto groups = parseBiwaCoreGroups(QString::fromUtf8(file.readAll()));
    REQUIRE(groups.size() >= 8);

    const auto& biwa = schemeCatalogue(SchemeDialect::Biwa);
    QSet<QString> expected;
    for (const auto& g : groups) {
        for (const auto& n : g.names) {
            if (!n.startsWith('_')) expected.insert(n);
        }
    }
    QSet<QString> actual;
    for (const auto& e : biwa) actual.insert(e.name);
    CHECK(actual == expected);
    CHECK(biwa.size() > 250);
    CHECK(contains(biwa, "string-append"));
    CHECK(contains(biwa, "hashtable-ref"));
    CHECK_FALSE(contains(biwa, "_define-record-type"));
    // Not allowed in the sandbox, so never suggested.
    CHECK_FALSE(contains(biwa, "js-eval"));
    CHECK_FALSE(contains(biwa, "load"));
    // Sorted by name for the hover lookup.
    CHECK(std::is_sorted(biwa.cbegin(), biwa.cend(),
                         [](const auto& a, const auto& b) { return a.name < b.name; }));
}

TEST_CASE("the Gambit catalogue has R7RS and Gambit names with signatures", "[assist][catalogue]") {
    const auto& gambit = schemeCatalogue(SchemeDialect::Gambit);
    CHECK(gambit.size() > 800);
    for (const char* name : {"car", "string-append", "call-with-current-continuation", "thread-start!",
                             "shell-command", "define-record-type", "with-exception-handler",
                             "u8vector-ref", "help"}) {
        INFO(name);
        CHECK(contains(gambit, name));
    }
    const auto it = std::find_if(gambit.cbegin(), gambit.cend(),
                                 [](const auto& e) { return e.name == "thread-start!"; });
    REQUIRE(it != gambit.cend());
    CHECK(it->signature.startsWith("(thread-start!"));
    CHECK_FALSE(it->doc.isEmpty());
    // Biwa has no Gambit extras.
    CHECK_FALSE(contains(schemeCatalogue(SchemeDialect::Biwa), "thread-start!"));
}

TEST_CASE("catalogue completions filter by the prefix before the cursor", "[assist][catalogue]") {
    const auto& biwa = schemeCatalogue(SchemeDialect::Biwa);
    const QString text = QStringLiteral("(string-ap)");
    const auto items = catalogueCompletions(biwa, text, 9, false);
    REQUIRE_FALSE(items.isEmpty());
    CHECK(labels(items).contains("string-append"));
    for (const auto& i : items) CHECK(i.label.startsWith("string-ap"));
    // The replacement covers the identifier around the cursor, caret inside.
    CHECK(items[0].replaceStart == 1);
    CHECK(items[0].replaceEnd == 10);
    CHECK(items[0].detail.startsWith("(string-append"));
    // Typing in the middle of a symbol uses the part before the caret as the prefix.
    CHECK(labels(catalogueCompletions(biwa, QStringLiteral("(string-append)"), 7, false)).contains("string"));
    // No prefix: nothing as you type, everything (capped) on request.
    CHECK(catalogueCompletions(biwa, "()", 1, false).isEmpty());
    CHECK(catalogueCompletions(biwa, "()", 1, true).size() == limits::kMaxCompletionItems);
    CHECK(catalogueCompletions(biwa, "(zzzzzz", 7, false).isEmpty());
    // A cursor inside a surrogate pair gives nothing rather than a broken range.
    const QString emoji = QStringLiteral("(") + QString::fromUtf8("\xF0\x9F\x98\x80");
    CHECK(catalogueCompletions(biwa, emoji, 2, false).isEmpty());
}

TEST_CASE("catalogue hover names the symbol under the pointer", "[assist][catalogue]") {
    const auto& gambit = schemeCatalogue(SchemeDialect::Gambit);
    const QString text = QStringLiteral("(map car xs)");
    const auto hover = catalogueHover(gambit, text, 2);
    REQUIRE(hover);
    CHECK(hover->contents.startsWith("(map proc"));
    CHECK(hover->rangeStart == 1);
    CHECK(hover->rangeEnd == 4);
    CHECK_FALSE(catalogueHover(gambit, text, 9));  // xs is not in the catalogue
    CHECK_FALSE(catalogueHover(gambit, "( )", 1));
    // A Biwa name with no curated signature shows its kind and group.
    const auto biwa = catalogueHover(schemeCatalogue(SchemeDialect::Biwa), "(let1 x 1 x)", 2);
    REQUIRE(biwa);
    CHECK(biwa->contents.contains("let1"));
}

TEST_CASE("the static source answers at once for its provider only", "[assist][catalogue]") {
    const auto source = makeStaticSchemeSource(SchemeDialect::Gambit);
    AssistRequest request;
    request.providerId = "gambit";
    request.language = "scheme";
    request.text = "(thread-st)";
    request.cursor = 10;
    CHECK(source->handles(request));
    request.providerId = "biwa";
    CHECK_FALSE(source->handles(request));
    request.providerId = "gambit";

    std::optional<AssistResult> got;
    source->complete(request, [&](AssistResult r) { got = r; });
    REQUIRE(got);  // synchronous
    CHECK(got->priority == kAssistPriorityStatic);
    REQUIRE_FALSE(got->items.isEmpty());
    CHECK(got->items[0].label.startsWith("thread-st"));

    request.text = "(thread-start! t)";
    request.cursor = 3;
    got.reset();
    source->hover(request, [&](AssistResult r) { got = r; });
    REQUIRE(got);
    CHECK(got->hover);
}
