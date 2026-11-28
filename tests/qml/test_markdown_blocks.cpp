#include <catch2/catch_test_macros.hpp>

#include <QVariantList>
#include <QVariantMap>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDate>

#include "ui/Cmark.hpp"
#include "ui/MarkdownBlocks.hpp"

namespace {

QVariantMap block(const QString& type,
                  const QString& content,
                  int depth = 0,
                  bool checked = false,
                  bool collapsed = false,
                  const QString& language = {},
                  int headingLevel = 0) {
    QVariantMap b;
    b["blockType"] = type;
    b["content"] = content;
    b["depth"] = depth;
    b["checked"] = checked;
    b["collapsed"] = collapsed;
    b["language"] = language;
    b["headingLevel"] = headingLevel;
    return b;
}

} // namespace

TEST_CASE("MarkdownBlocks: serialize/parse round-trip", "[qml][markdown]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("heading", "Title", 0, false, false, {}, 2));
    blocks.append(block("paragraph", "Hello\nWorld"));
    blocks.append(block("bulleted", "- item 1\n  continuation\n- item 2"));
    blocks.append(block("todo", "Task", 1, true));
    blocks.append(block("image", R"({"src":"file:///tmp/example.png","w":320,"h":240})"));
    blocks.append(block("columns", R"({"cols":["Left","Right"]})"));
    blocks.append(block("table", R"({"rows":[["Name","Status"],["Zinc","Ready"]]})"));
    blocks.append(block("kanban", R"({"columns":[{"title":"Todo","cards":["A"]},{"title":"Doing","cards":[]},{"title":"Done","cards":["B"]}]})"));
    blocks.append(block("chat", R"({"prompt":"Summarize","response":"Done","status":""})"));
    blocks.append(block("quote", "A\nB"));
    blocks.append(block("code", "int main() {\n  return 0;\n}", 0, false, false, "cpp"));
    blocks.append(block("divider", ""));
    blocks.append(block("toggle", "Summary", 0, false, true));

    const auto markdown = codec.serialize(blocks);
    REQUIRE(codec.isZincBlocksPayload(markdown));

    const auto parsed = codec.parse(markdown);
    REQUIRE(parsed.size() == blocks.size());

    for (int i = 0; i < blocks.size(); ++i) {
        const auto a = blocks[i].toMap();
        const auto b = parsed[i].toMap();
        REQUIRE(b.value("blockType") == a.value("blockType"));
        if (b.value("blockType").toString() == QStringLiteral("image")) {
            const auto aDoc = QJsonDocument::fromJson(a.value("content").toString().toUtf8());
            const auto bDoc = QJsonDocument::fromJson(b.value("content").toString().toUtf8());
            REQUIRE(aDoc.isObject());
            REQUIRE(bDoc.isObject());
            REQUIRE(aDoc.object().value("src").toString() == bDoc.object().value("src").toString());
            REQUIRE(aDoc.object().value("w").toInt() == bDoc.object().value("w").toInt());
            REQUIRE(aDoc.object().value("h").toInt() == bDoc.object().value("h").toInt());
        } else if (b.value("blockType").toString() == QStringLiteral("columns") ||
                   b.value("blockType").toString() == QStringLiteral("table")) {
            const auto aDoc = QJsonDocument::fromJson(a.value("content").toString().toUtf8());
            const auto bDoc = QJsonDocument::fromJson(b.value("content").toString().toUtf8());
            REQUIRE(aDoc.isObject());
            REQUIRE(bDoc.isObject());
            REQUIRE(aDoc.object() == bDoc.object());
        } else if (b.value("blockType").toString() == QStringLiteral("kanban")) {
            const auto aDoc = QJsonDocument::fromJson(a.value("content").toString().toUtf8());
            const auto bDoc = QJsonDocument::fromJson(b.value("content").toString().toUtf8());
            REQUIRE(aDoc.isObject());
            REQUIRE(bDoc.isObject());
            REQUIRE(aDoc.object() == bDoc.object());
        } else if (b.value("blockType").toString() == QStringLiteral("chat")) {
            const auto aDoc = QJsonDocument::fromJson(a.value("content").toString().toUtf8());
            const auto bDoc = QJsonDocument::fromJson(b.value("content").toString().toUtf8());
            REQUIRE(aDoc.isObject());
            REQUIRE(bDoc.isObject());
            REQUIRE(aDoc.object() == bDoc.object());
        } else {
            REQUIRE(b.value("content") == a.value("content"));
        }
        REQUIRE(b.value("depth") == a.value("depth"));
        REQUIRE(b.value("checked") == a.value("checked"));
        REQUIRE(b.value("collapsed") == a.value("collapsed"));
        REQUIRE(b.value("language") == a.value("language"));
        REQUIRE(b.value("headingLevel") == a.value("headingLevel"));
    }
}

TEST_CASE("MarkdownBlocks: parseWithSpans returns raw slices", "[qml][markdown]") {
    zinc::ui::MarkdownBlocks codec;

    const auto md = QStringLiteral(
        "<!-- zinc-blocks v1 -->\n"
        "\n"
        "## Title\n"
        "\n"
        "<!-- zinc-columns v1 {\"cols\":[\"A\",\"B\"]} -->\n"
        "\n"
        "<!-- zinc-table v1 {\"rows\":[[\"A\",\"B\"],[\"1\",\"2\"]]} -->\n"
        "\n"
        "<!-- zinc-kanban v1 {\"columns\":[{\"title\":\"Todo\",\"cards\":[\"A\"]},{\"title\":\"Done\",\"cards\":[]}]} -->\n"
        "\n"
        "![](/tmp/example.png)\n"
        "\n"
        "- item 1\n"
        "  continuation\n"
        "- item 2\n"
        "\n"
        "- [ ] Task\n"
        "\n"
        "---\n"
        "\n"
        "[Example](zinc://page/00000000-0000-0000-0000-000000000001)\n"
        "\n");

    const auto spans = codec.parseWithSpans(md);
    REQUIRE(spans.size() == 9);

    REQUIRE(spans[0].toMap().value("blockType").toString() == QStringLiteral("heading"));
    REQUIRE(spans[0].toMap().value("raw").toString() == QStringLiteral("## Title\n"));

    REQUIRE(spans[1].toMap().value("blockType").toString() == QStringLiteral("columns"));
    REQUIRE(spans[1].toMap().value("raw").toString().startsWith("<!-- zinc-columns"));

    REQUIRE(spans[2].toMap().value("blockType").toString() == QStringLiteral("table"));
    REQUIRE(spans[2].toMap().value("raw").toString().startsWith("<!-- zinc-table"));

    REQUIRE(spans[3].toMap().value("blockType").toString() == QStringLiteral("kanban"));
    REQUIRE(spans[3].toMap().value("raw").toString().startsWith("<!-- zinc-kanban"));

    REQUIRE(spans[4].toMap().value("blockType").toString() == QStringLiteral("image"));
    REQUIRE(spans[4].toMap().value("raw").toString() == QStringLiteral("![](/tmp/example.png)\n"));

    REQUIRE(spans[5].toMap().value("blockType").toString() == QStringLiteral("bulleted"));
    REQUIRE(spans[5].toMap().value("raw").toString().startsWith("- item 1"));

    REQUIRE(spans[6].toMap().value("blockType").toString() == QStringLiteral("todo"));
    REQUIRE(spans[6].toMap().value("raw").toString() == QStringLiteral("- [ ] Task\n"));

    REQUIRE(spans[7].toMap().value("blockType").toString() == QStringLiteral("divider"));
    REQUIRE(spans[7].toMap().value("raw").toString() == QStringLiteral("---\n"));

    REQUIRE(spans[8].toMap().value("blockType").toString() == QStringLiteral("paragraph"));
    REQUIRE(spans[8].toMap().value("raw").toString().startsWith("[Example]("));
}

TEST_CASE("MarkdownBlocks: standalone zinc page links remain paragraphs", "[qml][markdown]") {
    zinc::ui::MarkdownBlocks codec;

    const auto md = QStringLiteral("[Example](zinc://page/00000000-0000-0000-0000-000000000001)\n");
    const auto blocks = codec.parse(md);
    REQUIRE(blocks.size() == 1);
    const auto b = blocks[0].toMap();
    REQUIRE(b.value("blockType").toString() == QStringLiteral("paragraph"));
    REQUIRE(b.value("content").toString() == QStringLiteral("[Example](zinc://page/00000000-0000-0000-0000-000000000001)"));
}

TEST_CASE("MarkdownBlocks: legacy link blocks serialize to zinc page links", "[qml][markdown]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("link", "00000000-0000-0000-0000-000000000001|Example"));
    const auto md = codec.serializeContent(blocks);
    REQUIRE(md.contains(QStringLiteral("[Example](zinc://page/00000000-0000-0000-0000-000000000001)")));
}

TEST_CASE("MarkdownBlocks: source-preserving merge keeps untouched external Markdown bytes",
          "[qml][markdown][file-pages]") {
    zinc::ui::MarkdownBlocks codec;
    const auto original = QStringLiteral(
        "---\ntitle: Sample\ntags: [a, b]\n---\n\n"
        "Setext Heading\n==============\n\n"
        "* star bullet\n* another\n\n"
        "> quote line one\ncontinued lazily\n\n"
        "Last paragraph.\n");

    // The block editor's view of the file: parse, then serialize.
    const auto normalized = codec.serializeContent(codec.parse(original));
    REQUIRE(normalized != original);
    REQUIRE(codec.mergePreservingSource(original, normalized) == original);

    // An edit to one block rewrites only that block; front matter and lazy quotes keep their bytes.
    auto edited = normalized;
    edited.replace(QStringLiteral("Last paragraph."), QStringLiteral("Edited paragraph."));
    const auto merged = codec.mergePreservingSource(original, edited);
    REQUIRE(merged == QString(original).replace(QStringLiteral("Last paragraph."), QStringLiteral("Edited paragraph.")));

    // Inserted and removed blocks.
    const auto inserted = codec.mergePreservingSource(original, QStringLiteral("New first\n\n") + normalized);
    REQUIRE(inserted == QStringLiteral("New first\n\n") + original);
    auto removed = normalized;
    removed.replace(QStringLiteral("* star bullet\n* another\n\n"), QString());
    REQUIRE(codec.mergePreservingSource(original, removed)
            == QString(original).replace(QStringLiteral("* star bullet\n* another\n\n"), QString()));

    // The merged text always parses to the edited blocks.
    REQUIRE(codec.parse(merged) == codec.parse(edited));
    REQUIRE(codec.mergePreservingSource(QString(), QStringLiteral("Fresh\n")) == QStringLiteral("Fresh\n"));
}

TEST_CASE("MarkdownBlocks: recurring lists serialize as GFM task tables", "[qml][markdown][recurring]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("recurring",
                        R"({"title":"Groceries","columns":["Item","Qty"],"items":[)"
                        R"({"done":false,"cells":["Milk","2"]},)"
                        R"({"done":true,"cells":["Eggs | large","12"]}]})"));
    blocks.append(block("paragraph", "After"));

    const auto md = codec.serializeContent(blocks);
    REQUIRE(md == QStringLiteral(
        "<!-- zinc-recurring v1 {\"title\":\"Groceries\"} -->\n"
        "|   | Item | Qty |\n"
        "| :-: | --- | --- |\n"
        "| [ ] | Milk | 2 |\n"
        "| [x] | Eggs \\| large | 12 |\n"
        "\n"
        "After\n"));

    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 2);
    REQUIRE(parsed[0].toMap().value("blockType").toString() == QStringLiteral("recurring"));
    const auto a = QJsonDocument::fromJson(blocks[0].toMap().value("content").toString().toUtf8()).object();
    const auto b = QJsonDocument::fromJson(parsed[0].toMap().value("content").toString().toUtf8()).object();
    REQUIRE(a == b);
    REQUIRE(parsed[1].toMap().value("content").toString() == QStringLiteral("After"));

    const auto spans = codec.parseWithSpans(md);
    REQUIRE(spans.size() == 2);
    REQUIRE(spans[0].toMap().value("blockType").toString() == QStringLiteral("recurring"));
    REQUIRE(spans[0].toMap().value("raw").toString().endsWith(QStringLiteral("| 12 |\n")));
    REQUIRE(spans[0].toMap().value("content") == parsed[0].toMap().value("content"));
    REQUIRE(spans[1].toMap().value("blockType").toString() == QStringLiteral("paragraph"));
}

TEST_CASE("MarkdownBlocks: recurring list progress settings round-trip", "[qml][markdown][recurring]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("recurring",
                        R"({"progressLabel":"left","hideProgress":true,"columns":["Item"],"items":[)"
                        R"({"done":false,"cells":["Milk"]}]})"));
    const auto md = codec.serializeContent(blocks);
    REQUIRE(md.startsWith(QStringLiteral("<!-- zinc-recurring v1 {\"hideProgress\":true,\"progressLabel\":\"left\"} -->\n")));

    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 1);
    const auto a = QJsonDocument::fromJson(blocks[0].toMap().value("content").toString().toUtf8()).object();
    const auto b = QJsonDocument::fromJson(parsed[0].toMap().value("content").toString().toUtf8()).object();
    REQUIRE(a == b);
}

TEST_CASE("MarkdownBlocks: recurring list parsing tolerates hand-edited tables", "[qml][markdown][recurring]") {
    zinc::ui::MarkdownBlocks codec;

    const auto md = QStringLiteral(
        "<!-- zinc-recurring v1 {} -->\n"
        "| Done | Item |\n"
        "|---|---|\n"
        "|[X]|Bread|extra\n"
        "| | Butter |\n"
        "|[ ]|\n");
    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 1);
    const auto obj = QJsonDocument::fromJson(parsed[0].toMap().value("content").toString().toUtf8()).object();
    REQUIRE(obj.value("columns").toArray() == QJsonArray{QStringLiteral("Item")});
    const auto items = obj.value("items").toArray();
    REQUIRE(items.size() == 3);
    REQUIRE(items[0].toObject().value("done").toBool());
    REQUIRE(items[0].toObject().value("cells").toArray() == QJsonArray{QStringLiteral("Bread")});
    REQUIRE_FALSE(items[1].toObject().value("done").toBool());
    REQUIRE(items[1].toObject().value("cells").toArray() == QJsonArray{QStringLiteral("Butter")});
    REQUIRE(items[2].toObject().value("cells").toArray() == QJsonArray{QString()});

    // A bare marker (table deleted by hand) still yields an empty list block.
    const auto bare = codec.parse(QStringLiteral("<!-- zinc-recurring v1 {\"title\":\"Hardware\"} -->\n"));
    REQUIRE(bare.size() == 1);
    REQUIRE(bare[0].toMap().value("blockType").toString() == QStringLiteral("recurring"));
    const auto bareObj = QJsonDocument::fromJson(bare[0].toMap().value("content").toString().toUtf8()).object();
    REQUIRE(bareObj.value("title").toString() == QStringLiteral("Hardware"));
    REQUIRE(bareObj.value("columns").toArray() == QJsonArray{QStringLiteral("Item")});
    REQUIRE(bareObj.value("items").toArray().isEmpty());
}

namespace {

QJsonObject contentObject(const QVariant& block) {
    return QJsonDocument::fromJson(block.toMap().value("content").toString().toUtf8()).object();
}

} // namespace

TEST_CASE("MarkdownBlocks: month calendars serialize as mdcal-style GFM tables", "[qml][markdown][calendar]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("calendar",
                        R"({"view":"month","year":2026,"month":10,"crossPast":true,)"
                        R"("days":{"2026-10-03":["Dentist","Gym | pool"],"2026-10-31":["Party"]}})"));
    blocks.append(block("paragraph", "After"));

    const auto md = codec.serializeContent(blocks);
    REQUIRE(md == QStringLiteral(
        "<!-- zinc-calendar v1 {\"crossPast\":true,\"month\":10,\"view\":\"month\",\"year\":2026} -->\n"
        "**2026/10**\n"
        "\n"
        "| Sun | Mon | Tue | Wed | Thu | Fri | Sat |\n"
        "| :-: | :-: | :-: | :-: | :-: | :-: | :-: |\n"
        "|  |  |  |  | 1 | 2 | 3<br>- Dentist<br>- Gym \\| pool |\n"
        "| 4 | 5 | 6 | 7 | 8 | 9 | 10 |\n"
        "| 11 | 12 | 13 | 14 | 15 | 16 | 17 |\n"
        "| 18 | 19 | 20 | 21 | 22 | 23 | 24 |\n"
        "| 25 | 26 | 27 | 28 | 29 | 30 | 31<br>- Party |\n"
        "\n"
        "After\n"));

    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 2);
    REQUIRE(parsed[0].toMap().value("blockType").toString() == QStringLiteral("calendar"));
    REQUIRE(contentObject(parsed[0]) == contentObject(blocks[0]));
    REQUIRE(parsed[1].toMap().value("content").toString() == QStringLiteral("After"));

    const auto spans = codec.parseWithSpans(md);
    REQUIRE(spans.size() == 2);
    REQUIRE(spans[0].toMap().value("blockType").toString() == QStringLiteral("calendar"));
    REQUIRE(spans[0].toMap().value("raw").toString().endsWith(QStringLiteral("- Party |\n")));
    REQUIRE(spans[0].toMap().value("content") == parsed[0].toMap().value("content"));
    REQUIRE(spans[1].toMap().value("blockType").toString() == QStringLiteral("paragraph"));
}

TEST_CASE("MarkdownBlocks: calendar week numbers and Monday start", "[qml][markdown][calendar]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("calendar",
                        R"({"view":"month","year":2026,"month":10,"mondayFirst":true,"weekNumbers":true,)"
                        R"("days":{"2026-10-26":["Review"]}})"));
    const auto md = codec.serializeContent(blocks);
    REQUIRE(md == QStringLiteral(
        "<!-- zinc-calendar v1 {\"mondayFirst\":true,\"month\":10,\"view\":\"month\",\"weekNumbers\":true,\"year\":2026} -->\n"
        "**2026/10**\n"
        "\n"
        "| Week | Mon | Tue | Wed | Thu | Fri | Sat | Sun |\n"
        "| :-: | :-: | :-: | :-: | :-: | :-: | :-: | :-: |\n"
        "| 40 |  |  |  | 1 | 2 | 3 | 4 |\n"
        "| 41 | 5 | 6 | 7 | 8 | 9 | 10 | 11 |\n"
        "| 42 | 12 | 13 | 14 | 15 | 16 | 17 | 18 |\n"
        "| 43 | 19 | 20 | 21 | 22 | 23 | 24 | 25 |\n"
        "| 44 | 26<br>- Review | 27 | 28 | 29 | 30 | 31 |  |\n"));
    REQUIRE(contentObject(codec.parse(md).value(0)) == contentObject(blocks[0]));
}

TEST_CASE("MarkdownBlocks: journal calendars keep their source and scope", "[qml][markdown][calendar]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("calendar", R"({"view":"week","start":"2026-10-26","mondayFirst":true,)"
                                    R"("source":"journal","scope":"page","days":{}})"));
    const auto md = codec.serializeContent(blocks);
    REQUIRE(md.startsWith(QStringLiteral(
        "<!-- zinc-calendar v1 {\"mondayFirst\":true,\"scope\":\"page\",\"source\":\"journal\","
        "\"start\":\"2026-10-26\",\"view\":\"week\"} -->\n")));
    REQUIRE(contentObject(codec.parse(md).value(0)) == contentObject(blocks[0]));

    // A scope means nothing without the journal source; unknown sources are dropped.
    QVariantList local;
    local.append(block("calendar", R"({"view":"week","start":"2026-10-25","source":"elsewhere","scope":"page","days":{}})"));
    const auto localMd = codec.serializeContent(local);
    REQUIRE_FALSE(localMd.contains(QStringLiteral("source")));
    REQUIRE_FALSE(localMd.contains(QStringLiteral("scope")));
}

TEST_CASE("MarkdownBlocks: week calendars hold one row that may span two months", "[qml][markdown][calendar]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("calendar",
                        R"({"view":"week","start":"2026-10-25","weekNumbers":true,)"
                        R"("days":{"2026-10-25":["Brunch"],"2026-11-01":["Run"]}})"));
    const auto md = codec.serializeContent(blocks);
    REQUIRE(md == QStringLiteral(
        "<!-- zinc-calendar v1 {\"start\":\"2026-10-25\",\"view\":\"week\",\"weekNumbers\":true} -->\n"
        "**2026/10/25 - 2026/10/31**\n"
        "\n"
        "| Week | Sun | Mon | Tue | Wed | Thu | Fri | Sat |\n"
        "| :-: | :-: | :-: | :-: | :-: | :-: | :-: | :-: |\n"
        "| 44 | 25<br>- Brunch | 26 | 27 | 28 | 29 | 30 | 31 |\n"));
    // 2026-11-01 lies outside the week, so it is not written and does not come back.
    const auto parsed = contentObject(codec.parse(md).value(0));
    REQUIRE(parsed.value("days").toObject() == QJsonObject{{"2026-10-25", QJsonArray{"Brunch"}}});
    REQUIRE(parsed.value("start").toString() == QStringLiteral("2026-10-25"));
}

TEST_CASE("MarkdownBlocks: year calendars write twelve labelled month tables", "[qml][markdown][calendar]") {
    zinc::ui::MarkdownBlocks codec;

    QVariantList blocks;
    blocks.append(block("calendar",
                        R"({"view":"year","year":2026,"days":{"2026-01-01":["New year"],"2026-12-25":["Holiday"]}})"));
    blocks.append(block("paragraph", "**Not a month**"));
    const auto md = codec.serializeContent(blocks);

    REQUIRE(md.startsWith(QStringLiteral(
        "<!-- zinc-calendar v1 {\"view\":\"year\",\"year\":2026} -->\n"
        "**2026/1**\n"
        "\n"
        "| Sun | Mon | Tue | Wed | Thu | Fri | Sat |\n"
        "| :-: | :-: | :-: | :-: | :-: | :-: | :-: |\n"
        "|  |  |  |  | 1<br>- New year | 2 | 3 |\n")));
    REQUIRE(md.contains(QStringLiteral("\n\n**2026/2**\n\n| Sun |")));
    // February 2026 starts on Sunday and fills exactly four rows.
    REQUIRE(md.contains(QStringLiteral("| 22 | 23 | 24 | 25 | 26 | 27 | 28 |\n\n**2026/3**\n")));
    REQUIRE(md.count(QStringLiteral("\n| :-: | :-: | :-: | :-: | :-: | :-: | :-: |\n")) == 12);
    REQUIRE(md.endsWith(QStringLiteral("25<br>- Holiday | 26 |\n| 27 | 28 | 29 | 30 | 31 |  |  |\n\n**Not a month**\n")));

    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 2);
    REQUIRE(contentObject(parsed[0]) == contentObject(blocks[0]));
    REQUIRE(parsed[1].toMap().value("content").toString() == QStringLiteral("**Not a month**"));

    const auto spans = codec.parseWithSpans(md);
    REQUIRE(spans.size() == 2);
    REQUIRE(spans[0].toMap().value("content") == parsed[0].toMap().value("content"));
    REQUIRE(spans[1].toMap().value("raw").toString().startsWith(QStringLiteral("**Not a month**")));
}

TEST_CASE("MarkdownBlocks: calendar parsing tolerates hand-edited tables", "[qml][markdown][calendar]") {
    zinc::ui::MarkdownBlocks codec;

    // No label, struck-out day numbers, bare items without a day number, and "*" bullets.
    const auto md = QStringLiteral(
        "<!-- zinc-calendar v1 {\"view\":\"month\",\"year\":2026,\"month\":2} -->\n"
        "|Sun|Mon|Tue|Wed|Thu|Fri|Sat|\n"
        "|:-:|:-:|:-:|:-:|:-:|:-:|:-:|\n"
        "|~~1~~<br>- Moved in|Call mom|3<br>* Pay rent<br>  |4|5|6|7|\n"
        "\n"
        "| Other | table |\n"
        "| --- | --- |\n");
    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 2);
    const auto days = contentObject(parsed[0]).value("days").toObject();
    REQUIRE(days == QJsonObject{{"2026-02-01", QJsonArray{"Moved in"}},
                                {"2026-02-02", QJsonArray{"Call mom"}},
                                {"2026-02-03", QJsonArray{"Pay rent"}}});
    // A plain table after a blank line is not taken into the calendar.
    REQUIRE(parsed[1].toMap().value("blockType").toString() != QStringLiteral("calendar"));

    // A bare marker yields an empty calendar; bad fields fall back to defaults.
    const auto bare = codec.parse(QStringLiteral("<!-- zinc-calendar v1 {\"view\":\"week\",\"start\":\"nope\"} -->\n"));
    REQUIRE(bare.size() == 1);
    REQUIRE(bare[0].toMap().value("blockType").toString() == QStringLiteral("calendar"));
    const auto bareObj = contentObject(bare[0]);
    REQUIRE(bareObj.value("view").toString() == QStringLiteral("week"));
    REQUIRE(QDate::fromString(bareObj.value("start").toString(), Qt::ISODate).isValid());
    REQUIRE(bareObj.value("days").toObject().isEmpty());
}

TEST_CASE("MarkdownBlocks: a toggle body round-trips as a multi-line details element", "[markdown][toggle]") {
    zinc::ui::MarkdownBlocks codec;
    QVariantList blocks;
    blocks.append(block("toggle", "Thinking\nFirst thought.\n\nSecond paragraph.", 0, false, true));
    blocks.append(block("toggle", "Open one\nBody", 0, false, false));
    blocks.append(block("paragraph", "After"));

    const auto markdown = codec.serialize(blocks);
    CHECK(markdown.contains(QStringLiteral(
        "<details><summary>Thinking</summary>\n\nFirst thought.\n\nSecond paragraph.\n\n</details>")));
    CHECK(markdown.contains(QStringLiteral("<details open><summary>Open one</summary>\n\nBody\n\n</details>")));

    const auto content = codec.serializeContent(blocks);
    CHECK(content.contains(QStringLiteral("<summary>Thinking</summary>\n\nFirst thought.")));

    for (const auto& parsed : {codec.parse(markdown), codec.parseWithSpans(markdown)}) {
        REQUIRE(parsed.size() == 3);
        CHECK(parsed[0].toMap().value("blockType").toString() == QStringLiteral("toggle"));
        CHECK(parsed[0].toMap().value("content").toString()
              == QStringLiteral("Thinking\nFirst thought.\n\nSecond paragraph."));
        CHECK(parsed[0].toMap().value("collapsed").toBool());
        CHECK(parsed[1].toMap().value("content").toString() == QStringLiteral("Open one\nBody"));
        CHECK_FALSE(parsed[1].toMap().value("collapsed").toBool());
        CHECK(parsed[2].toMap().value("content").toString() == QStringLiteral("After"));
    }
}

TEST_CASE("MarkdownBlocks: a toggle without a body keeps the one-line form", "[markdown][toggle]") {
    zinc::ui::MarkdownBlocks codec;
    QVariantList blocks;
    blocks.append(block("toggle", "Summary\n\n", 0, false, true));
    CHECK(codec.serialize(blocks).contains(QStringLiteral("<details><summary>Summary</summary></details>")));
}

TEST_CASE("MarkdownBlocks: an unclosed details element is not swallowed", "[markdown][toggle]") {
    zinc::ui::MarkdownBlocks codec;
    const auto parsed = codec.parse(QStringLiteral("<details><summary>S</summary>\n\nloose text\n"));
    REQUIRE(parsed.size() >= 2);
    CHECK(parsed.last().toMap().value("content").toString().contains(QStringLiteral("loose text")));
}

// plan/scheme-repl.md step 1: a REPL cell is a code block with the reserved language
// `zinc-repl`. Pages sync as Markdown, so this round trip is what an older client (which
// knows nothing of REPL cells and keeps it as an ordinary code block) also performs.
TEST_CASE("MarkdownBlocks: a zinc-repl cell round-trips as a fenced code block", "[qml][markdown][repl]") {
    zinc::ui::MarkdownBlocks codec;
    const QString source = QStringLiteral("(define radius 3)\n\n(* radius radius) ; \"area\"\n  (display \"λ 😀\")");
    QVariantList blocks;
    blocks.append(block("paragraph", "Before"));
    blocks.append(block("code", source, 0, false, false, "zinc-repl"));
    blocks.append(block("code", "(+ 1 2)", 0, false, false, "scheme"));

    const QString markdown = codec.serialize(blocks);
    REQUIRE(markdown.contains("```zinc-repl\n" + source + "\n```"));
    REQUIRE(markdown.contains("```scheme\n(+ 1 2)\n```"));

    const QVariantList parsed = codec.parse(markdown);
    REQUIRE(parsed.size() == 3);
    CHECK(parsed[1].toMap().value("blockType").toString() == "code");
    CHECK(parsed[1].toMap().value("language").toString() == "zinc-repl");
    CHECK(parsed[1].toMap().value("content").toString() == source);
    CHECK(parsed[2].toMap().value("language").toString() == "scheme");
    // A second pass (an older client saving the page again) changes nothing.
    CHECK(codec.serialize(parsed) == markdown);
}

// plan/language-providers.md, milestone 2: an external provider's cell is stored as
// "zinc-repl:<packageId>/<providerId>". The fence contains ':' and '/', so prove they survive
// every Markdown path: parse, serialize, span parse and merge (Markdown editor mode), a second
// pass by an older client, and cmark-gfm rendering (an old client or export shows a code block).
TEST_CASE("MarkdownBlocks: an external provider fence round-trips", "[qml][markdown][repl][external-repl]") {
    zinc::ui::MarkdownBlocks codec;
    const QString fence = QStringLiteral("zinc-repl:org.example.python-repl/python");
    const QString code = QStringLiteral("x = 41\nx + 1  # \"area\" \u03bb \U0001F600");
    QVariantList blocks;
    blocks.append(block("paragraph", "Before"));
    blocks.append(block("code", code, 0, false, false, fence));
    blocks.append(block("code", "(+ 1 2)", 0, false, false, "zinc-repl-gambit"));
    blocks.append(block("paragraph", "After"));

    const QString markdown = codec.serialize(blocks);
    REQUIRE(markdown.contains("```" + fence + "\n" + code + "\n```"));

    const QVariantList parsed = codec.parse(markdown);
    REQUIRE(parsed.size() == 4);
    CHECK(parsed[1].toMap().value("blockType").toString() == "code");
    CHECK(parsed[1].toMap().value("language").toString() == fence);
    CHECK(parsed[1].toMap().value("content").toString() == code);
    CHECK(parsed[2].toMap().value("language").toString() == "zinc-repl-gambit");
    // An older client saving the page again changes nothing.
    CHECK(codec.serialize(parsed) == markdown);

    // Markdown editor mode: spans keep the raw fence, and merging an unrelated edit keeps it.
    const QVariantList spans = codec.parseWithSpans(markdown);
    REQUIRE(spans.size() == 4);
    CHECK(spans[1].toMap().value("language").toString() == fence);
    const QString edited = markdown + "\n\nAppended";
    const QString merged = codec.mergePreservingSource(markdown, edited);
    CHECK(merged == edited);
    CHECK(merged.contains("```" + fence + "\n"));
}

TEST_CASE("MarkdownBlocks: an external fence nobody provides stays an ordinary code block", "[qml][markdown][repl][external-repl]") {
    // A peer without the package (or with it disabled) parses the same Markdown: the block is a
    // code block with the fence as its language, edits keep it, and it serializes back unchanged.
    zinc::ui::MarkdownBlocks codec;
    const QString fence = QStringLiteral("zinc-repl:org.example.gone/lang");
    const QString markdown = QStringLiteral("```") + fence + QStringLiteral("\nprint(1)\n```\n");
    QVariantList parsed = codec.parse(markdown);
    REQUIRE(parsed.size() == 1);
    QVariantMap code = parsed[0].toMap();
    CHECK(code.value("blockType").toString() == "code");
    CHECK(code.value("language").toString() == fence);
    code["content"] = "print(2)\nprint(3)";  // the user edits the source
    parsed[0] = code;
    const QString edited = codec.serialize(parsed);
    CHECK(edited.contains("```" + fence + "\nprint(2)\nprint(3)\n```"));
    CHECK(codec.parse(edited)[0].toMap().value("language").toString() == fence);
}

TEST_CASE("Cmark: an external provider fence renders as a code block", "[qml][cmark][repl][external-repl]") {
    zinc::ui::Cmark cmark;
    const auto html = cmark.toHtml(QStringLiteral("```zinc-repl:org.example.python-repl/python\nx = 1\n```"));
    // Zinc's renderer drops info strings: the cell shows as a plain code block, source intact,
    // and the fence line does not leak into the text.
    CHECK(html.contains(QStringLiteral("<pre><code>x = 1\n</code></pre>")));
    CHECK_FALSE(html.contains(QStringLiteral("zinc-repl")));
}
