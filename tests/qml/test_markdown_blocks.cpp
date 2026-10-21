#include <catch2/catch_test_macros.hpp>

#include <QVariantList>
#include <QVariantMap>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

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
