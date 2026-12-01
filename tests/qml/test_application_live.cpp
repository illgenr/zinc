// Milestone 1 part B: the pure core of live-document editing (authority choice, block handles, the
// insert transform) and the Markdown fence round trip it relies on. Integration tests of the live
// editors are in test_live_document_seam_qml.cpp.
#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QJsonArray>
#include <QSignalSpy>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QVariantList>

#include "application/Authority.hpp"
#include "application/Dispatcher.hpp"
#include "application/Envelope.hpp"
#include "application/Revision.hpp"
#include "application/Schema.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "application/BlockHandle.hpp"
#include "application/DocumentTransform.hpp"
#include "application/Limits.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/TextDiff.hpp"

namespace Catch {
template <>
struct StringMaker<QString> {
    static std::string convert(const QString& value) { return "\"" + value.toStdString() + "\""; }
};
} // namespace Catch

namespace {

using namespace zinc::application;

EndpointInfo ep(const QString& id, EndpointState state, bool visible = false, EndpointKind kind = EndpointKind::Block, int order = 0) {
    EndpointInfo e;
    e.registrationId = id;
    e.state = state;
    e.visible = visible;
    e.kind = kind;
    e.registrationOrder = order;
    return e;
}

BlockSpec code(const QString& text, const QString& language = {}) { return BlockSpec{QStringLiteral("code"), text, language}; }
BlockSpec para(const QString& text) { return BlockSpec{QStringLiteral("paragraph"), text, {}}; }

} // namespace

TEST_CASE("application: chooseAuthority follows the ownership table", "[application][live-document][authority]") {
    CHECK(chooseAuthority({}).kind == Authority::Kind::Headless);

    SECTION("any loading endpoint is busy") {
        const auto a = chooseAuthority({ep("a", EndpointState::Clean), ep("b", EndpointState::Loading)});
        CHECK(a.kind == Authority::Kind::Busy);
        CHECK(a.busyReason == "loading");
    }
    SECTION("two dirty copies are busy and loading beats dirty") {
        const auto a = chooseAuthority({ep("a", EndpointState::Dirty), ep("b", EndpointState::Dirty), ep("c", EndpointState::Clean)});
        CHECK(a.kind == Authority::Kind::Busy);
        CHECK(a.busyReason == "competing-dirty-copies");
        CHECK(a.copies == 2);
        CHECK(chooseAuthority({ep("a", EndpointState::Dirty), ep("b", EndpointState::Dirty), ep("c", EndpointState::Loading)}).busyReason == "loading");
    }
    SECTION("exactly one dirty endpoint owns the page wherever it lives") {
        const auto a = chooseAuthority({ep("vis", EndpointState::Clean, true), ep("bg", EndpointState::Dirty, false, EndpointKind::Markdown)},
                                       QStringLiteral("vis"));
        CHECK(a.kind == Authority::Kind::Endpoint);
        CHECK(a.registrationId == "bg");
    }
    SECTION("a single clean endpoint is chosen") {
        const auto a = chooseAuthority({ep("only", EndpointState::Clean)});
        CHECK(a.kind == Authority::Kind::Endpoint);
        CHECK(a.registrationId == "only");
    }
    SECTION("among clean copies: preferred, then visible, then block mode, then earliest") {
        const auto list = QList<EndpointInfo>{ep("md-vis", EndpointState::Clean, true, EndpointKind::Markdown, 1),
                                              ep("blk-bg", EndpointState::Clean, false, EndpointKind::Block, 2),
                                              ep("blk-bg-early", EndpointState::Clean, false, EndpointKind::Block, 0)};
        CHECK(chooseAuthority(list, QStringLiteral("blk-bg")).registrationId == "blk-bg");
        CHECK(chooseAuthority(list).registrationId == "md-vis");
        const auto noVisible = QList<EndpointInfo>{ep("md", EndpointState::Clean, false, EndpointKind::Markdown, 0),
                                                   ep("blk", EndpointState::Clean, false, EndpointKind::Block, 5)};
        CHECK(chooseAuthority(noVisible).registrationId == "blk");
        CHECK(chooseAuthority({ep("late", EndpointState::Clean, false, EndpointKind::Block, 4), ep("early", EndpointState::Clean, false, EndpointKind::Block, 1)}).registrationId == "early");
    }
    SECTION("an unknown preferred registration is ignored") {
        CHECK(chooseAuthority({ep("a", EndpointState::Clean)}, QStringLiteral("gone")).registrationId == "a");
    }
}

TEST_CASE("application: block handles round trip and resolve in the documented order", "[application][live-document][handle]") {
    BlockHandle block;
    block.kind = BlockHandle::Kind::Block;
    block.registrationId = "ab12cd34ef56";
    block.epoch = 7;
    block.blockId = "0c0ffee0-1111-2222-3333-444455556666";
    const auto text = encodeBlockHandle(block);
    CHECK(text == "bh1.ab12cd34ef56.7.0c0ffee0-1111-2222-3333-444455556666");
    CHECK(text.toUtf8().size() < 128);
    const auto back = decodeBlockHandle(text);
    REQUIRE(back);
    CHECK(back->kind == BlockHandle::Kind::Block);
    CHECK(back->registrationId == block.registrationId);
    CHECK(back->epoch == 7);
    CHECK(back->blockId == block.blockId);

    BlockHandle md;
    md.kind = BlockHandle::Kind::Text;
    md.registrationId = "ab12cd34ef56";
    md.epoch = 2;
    md.textSeq = 9;
    md.ordinal = 3;
    const auto mdBack = decodeBlockHandle(encodeBlockHandle(md));
    REQUIRE(mdBack);
    CHECK(mdBack->kind == BlockHandle::Kind::Text);
    CHECK(mdBack->textSeq == 9);
    CHECK(mdBack->ordinal == 3);

    BlockHandle headless;
    headless.kind = BlockHandle::Kind::Headless;
    headless.revision = "r1-0123456789abcdef0123456789abcdef";
    headless.ordinal = 4;
    const auto hBack = decodeBlockHandle(encodeBlockHandle(headless));
    REQUIRE(hBack);
    CHECK(hBack->kind == BlockHandle::Kind::Headless);
    CHECK(hBack->revision == headless.revision);
    CHECK(hBack->ordinal == 4);

    for (const char* bad : {"", "bh2.a.1.b", "bh1.", "bh1.a", "bh1.a.1", "bh1.a.x.b", "bh1.a b.1.c", "bh1.h.nope.1", "blk-17", "bh1..1.x"}) {
        INFO(bad);
        CHECK_FALSE(decodeBlockHandle(QString::fromUtf8(bad)).has_value());
    }

    HandleTarget target;
    target.registrationId = "ab12cd34ef56";
    target.kind = EndpointKind::Block;
    target.epoch = 7;
    target.hasBlock = [&](const QString& id) { return id == block.blockId; };
    CHECK_FALSE(staleReason(block, target).has_value());

    auto other = block;
    other.registrationId = "ffffffffffff";
    CHECK(staleReason(other, target) == QString("page-closed"));
    CHECK(staleReason(headless, target) == QString("page-closed"));
    other = block;
    other.epoch = 6;
    CHECK(staleReason(other, target) == QString("handle-expired"));
    other = block;
    other.blockId = "gone";
    CHECK(staleReason(other, target) == QString("block-deleted"));
    // Registration is checked before epoch, epoch before the block.
    other.registrationId = "ffffffffffff";
    other.epoch = 1;
    CHECK(staleReason(other, target) == QString("page-closed"));
    // A Markdown handle against a block endpoint (and the reverse) is expired.
    CHECK(staleReason(md, target) == QString("handle-expired"));  // same registration, wrong kind and epoch
    md.registrationId = target.registrationId;
    md.epoch = 7;
    CHECK(staleReason(md, target) == QString("handle-expired"));
    target.kind = EndpointKind::Markdown;
    target.textSeq = 9;
    CHECK_FALSE(staleReason(md, target).has_value());
    target.textSeq = 10;
    CHECK(staleReason(md, target) == QString("revision-changed"));
}

TEST_CASE("application: insert validation rejects what it cannot store exactly", "[application][live-document][transform]") {
    CHECK_FALSE(validateInsertBlocks({code("a"), para("hello")}).has_value());
    CHECK_FALSE(validateInsertBlocks({code("", "")}).has_value());

    const auto reason = [](const QList<BlockSpec>& blocks) {
        const auto err = validateInsertBlocks(blocks);
        return err ? err->details.value("reason").toString() : QString();
    };
    CHECK(validateInsertBlocks({}).has_value());
    QList<BlockSpec> many;
    for (int i = 0; i <= limits::kMaxBlocksPerInsert; ++i) many.append(para("x"));
    CHECK(validateInsertBlocks(many)->code == ErrorCode::LimitExceeded);

    CHECK(reason({BlockSpec{"heading", "x", {}}}) == "unsupported-block-type");
    CHECK(reason({code("x", "zinc-repl")}) == "reserved-language");
    CHECK(reason({code("x", "zinc-repl-gambit")}) == "reserved-language");
    CHECK(reason({code("x", "ZINC-REPL:p/q")}) == "pattern");  // ':' is not in the language pattern anyway
    CHECK(reason({code("x", "Zinc-Repl")}) == "reserved-language");
    CHECK(reason({code("x", "py thon")}) == "pattern");
    CHECK(reason({code("x", "a`b")}) == "pattern");
    CHECK(reason({code("x", QString(65, 'a'))}) == "maxLength");
    CHECK_FALSE(validateInsertBlocks({code("x", "c++"), code("x", "C#"), code("x", "scheme.gambit-1_0")}).has_value());
    CHECK(reason({BlockSpec{"paragraph", "x", "py"}}) == "unknown-field");
    CHECK(reason({para("")}) == "paragraph-not-representable");
    CHECK(reason({para("a\n\nb")}) == "paragraph-not-representable");
    CHECK(reason({para("a\n")}) == "paragraph-not-representable");
    CHECK_FALSE(validateInsertBlocks({para("a\nb")}).has_value());
    CHECK(reason({code(QString(QChar(0xD800)))}) == "invalid-text");
    CHECK_FALSE(validateInsertBlocks({code(QString::fromUtf8("\xF0\x9F\x98\x80 \xC3\xA9"))}).has_value());
    // Index in the failing path.
    const auto err = validateInsertBlocks({para("ok"), code("x", "zinc-repl")});
    CHECK(err->details.value("path").toString() == "params.blocks[1].language");
}

TEST_CASE("application: code fences cannot be closed by their body", "[application][live-document][transform]") {
    CHECK(codeFenceFor("plain") == "```");
    CHECK(codeFenceFor("") == "```");
    CHECK(codeFenceFor("a\n```\nb") == "````");
    CHECK(codeFenceFor("a\n  ```  \nb") == "````");
    CHECK(codeFenceFor("a\n````\n```\n") == "`````");
    CHECK(codeFenceFor("x ``` y") == "```");          // not a line of only backticks
    CHECK(codeFenceFor("```js\ncode") == "```");     // an info string does not close a fence
    CHECK(blockMarkdown(code("hi\n", "py")) == "```py\nhi\n\n```");
    CHECK(blockMarkdown(code("", "")) == "```\n\n```");
}

TEST_CASE("application: paragraph text is escaped where a line would start another block", "[application][live-document][transform]") {
    CHECK(blockContent(para("plain text")) == "plain text");
    CHECK(blockContent(para("# not a heading")) == "\\# not a heading");
    CHECK(blockContent(para("> quote")) == "\\> quote");
    CHECK(blockContent(para("- item")) == "\\- item");
    CHECK(blockContent(para("1. one")) == "1\\. one");
    CHECK(blockContent(para("---")) == "\\---");
    CHECK(blockContent(para("```x")) == "\\```x");
    CHECK(blockContent(para("<!-- c -->")) == "\\<!-- c -->");
    CHECK(blockContent(para("| a | b |")) == "\\| a | b |");
    CHECK(blockContent(para("![x](y)")) == "\\![x](y)");
    CHECK(blockContent(para("first\n# second")) == "first\n\\# second");
    CHECK(blockContent(para("a # b - c 1. d")) == "a # b - c 1. d");   // only line starts
    CHECK(blockContent(para("#hashtag")) == "#hashtag");                // a heading needs a space
    CHECK(blockContent(para("-5 is negative")) == "-5 is negative");
}

TEST_CASE("application: splicing places a block after another and keeps the rest", "[application][live-document][transform]") {
    const QString md = "first\n\nsecond\n";
    // `first` ends at 5, `second` starts at 7.
    const auto s = spliceInsertAfter(md, 5, 7, "NEW");
    CHECK(md.left(s.position) + s.text + md.mid(s.position) == "first\n\nNEW\n\nsecond\n");
    // Last block: trailing text is untouched.
    const auto last = spliceInsertAfter(md, 13, std::nullopt, "NEW");
    CHECK(md.left(last.position) + last.text + md.mid(last.position) == "first\n\nsecond\n\nNEW\n");
    // Adjacent blocks separated by a single newline get their blank line back.
    const QString tight = "# h\ntext";
    const auto t = spliceInsertAfter(tight, 3, 4, "NEW");
    CHECK(tight.left(t.position) + t.text + tight.mid(t.position) == "# h\n\nNEW\n\ntext");
}

TEST_CASE("markdown blocks: code bodies round trip byte for byte with a longer fence", "[qml][application][live-document][markdown]") {
    zinc::ui::MarkdownBlocks codec;
    const auto roundTrip = [&](const QString& body, const QString& language) {
        QVariantMap block{{"blockType", "code"}, {"content", body}, {"language", language}};
        const auto md = codec.serializeContent(QVariantList{block});
        const auto parsed = codec.parse(md);
        INFO(md.toStdString());
        REQUIRE(parsed.size() == 1);
        CHECK(parsed.first().toMap().value("blockType").toString() == "code");
        CHECK(parsed.first().toMap().value("content").toString() == body);
        CHECK(parsed.first().toMap().value("language").toString() == language);
        const auto spans = codec.parseWithSpans(md);
        REQUIRE(spans.size() == 1);
        CHECK(spans.first().toMap().value("content").toString() == body);
    };
    roundTrip("plain", "");
    roundTrip("trailing\n", "py");
    roundTrip("\nleading and trailing\n\n", "");
    roundTrip("", "");
    roundTrip("line 1\nline 2 with ```fence```\n", "");
    roundTrip("a\n```\nb\n```\n", "");
    roundTrip("a\n````\nb\n", "scheme");
    roundTrip("# not a heading\n- not a list\n> not a quote\n<!-- zinc-table v1 {} -->", "");
    roundTrip(QString::fromUtf8("h\xC3\xA9llo \xF0\x9F\x98\x80\r\nnext\r\n"), "c++");
}


namespace {

struct HeadlessFixture {
    QTemporaryDir dir;
    zinc::ui::DataStore store;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    Dispatcher dispatcher;

    HeadlessFixture() {
        const auto old = qgetenv("ZINC_DB_PATH");
        qputenv("ZINC_DB_PATH", dir.filePath("a.db").toUtf8());
        REQUIRE(store.initialize());
        if (old.isNull()) qunsetenv("ZINC_DB_PATH");
        else qputenv("ZINC_DB_PATH", old);
        services = std::make_unique<zinc::ui::DataStoreServices>(store);
    }

    ResponseEnvelope call(const QString& method, const QJsonObject& params, const ExecutionContext* context = nullptr) {
        const QJsonObject req{{"apiVersion", 1}, {"id", "r1"}, {"method", method}, {"params", params}};
        const auto c = context ? *context : services->context(false);
        return dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), c);
    }

    QString newPage(const QString& markdown) {
        const auto id = call("pages.create", {{"title", "Doc"}}).result.value("pageId").toString();
        REQUIRE_FALSE(id.isEmpty());
        REQUIRE(store.savePageContentMarkdown(id, markdown));
        return id;
    }

    static QString handleFor(const QString& pageId, const QString& markdown, int ordinal) {
        BlockHandle h;
        h.kind = BlockHandle::Kind::Headless;
        h.revision = revisionFor(pageId, markdown);
        h.ordinal = ordinal;
        return encodeBlockHandle(h);
    }

    static QJsonObject insertParams(const QString& pageId, const QString& handle, const QJsonArray& blocks) {
        return {{"pageId", pageId},
                {"position", "after"},
                {"target", QJsonObject{{"kind", "block"}, {"handle", handle}}},
                {"blocks", blocks}};
    }
};

QJsonObject codeBlock(const QString& text, const QString& language = {}) {
    QJsonObject b{{"type", "code"}, {"text", text}};
    if (!language.isNull()) b.insert("language", language);
    return b;
}

QString codeOf(const ResponseEnvelope& r) { return r.ok ? QString() : codeString(r.error.code); }

} // namespace

TEST_CASE("blocks.insert: closed page, positional handle, exact code text", "[qml][application][live-document][headless-insert]") {
    HeadlessFixture f;
    const QString original = "<!-- zinc-blocks v1 -->\n\nfirst\n\nsecond\n";
    const auto id = f.newPage(original);
    const auto text = QString::fromUtf8("line 1\nline 2 with ```fence```\n\n\xC3\xA9 \xF0\x9F\x98\x80\n# not a heading\n");
    const auto handle = HeadlessFixture::handleFor(id, f.store.getPageContentMarkdown(id), 0);

    const auto r = f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {codeBlock(text, "py"), QJsonObject{{"type", "paragraph"}, {"text", "# literal"}}}));
    REQUIRE(r.ok);
    const auto* op = f.dispatcher.registry().find("blocks.insert");
    REQUIRE(op);
    CHECK_FALSE(validateAgainstSchema(r.result, op->result, "result").has_value());
    CHECK(r.result.value("durability").toString() == "persisted");
    const auto stored = f.store.getPageContentMarkdown(id);
    CHECK(r.result.value("revision").toString() == revisionFor(id, stored));
    // Only the spliced bytes differ from the original.
    const auto at = original.indexOf("first") + 5;
    CHECK(stored.left(at) == original.left(at));
    CHECK(stored.endsWith("\n\nsecond\n"));
    zinc::ui::MarkdownBlocks codec;
    const auto blocks = codec.parse(stored);
    REQUIRE(blocks.size() == 4);
    CHECK(blocks.at(1).toMap().value("blockType").toString() == "code");
    CHECK(blocks.at(1).toMap().value("content").toString() == text);
    CHECK(blocks.at(1).toMap().value("language").toString() == "py");
    CHECK(blocks.at(2).toMap().value("blockType").toString() == "paragraph");
    CHECK(blocks.at(2).toMap().value("content").toString() == "\\# literal");
    CHECK(blocks.at(3).toMap().value("content").toString() == "second");

    // The returned handles name the new blocks and are valid for the new text.
    const auto inserted = r.result.value("inserted").toArray();
    REQUIRE(inserted.size() == 2);
    CHECK(inserted.at(0).toObject().value("type").toString() == "code");
    const auto chained = f.call("blocks.insert", HeadlessFixture::insertParams(id, inserted.at(1).toObject().value("handle").toString(), {codeBlock("tail")}));
    REQUIRE(chained.ok);
    CHECK(codec.parse(f.store.getPageContentMarkdown(id)).size() == 5);

    // The first handle expired with the text.
    const auto stale = f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {codeBlock("x")}));
    CHECK(codeOf(stale) == "stale-target");
    CHECK(stale.error.details.value("reason").toString() == "revision-changed");
}

TEST_CASE("blocks.insert: validation and preconditions leave the page untouched", "[qml][application][live-document][headless-insert]") {
    HeadlessFixture f;
    const auto id = f.newPage("first\n\nsecond");
    const auto md = f.store.getPageContentMarkdown(id);
    const auto handle = HeadlessFixture::handleFor(id, md, 0);
    const auto unchanged = [&] { return f.store.getPageContentMarkdown(id) == md; };

    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {codeBlock("a"), codeBlock("b", "zinc-repl")}))) == "invalid-arguments");
    CHECK(unchanged());
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {QJsonObject{{"type", "heading"}, {"text", "x"}}}))) == "invalid-arguments");
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {QJsonObject{{"type", "code"}, {"text", "x"}, {"extra", 1}}}))) == "invalid-arguments");
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {}))) == "invalid-arguments");
    QJsonArray many;
    for (int i = 0; i < limits::kMaxBlocksPerInsert + 1; ++i) many.append(codeBlock("x"));
    const auto tooMany = f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, many));
    CHECK(codeOf(tooMany) == "limit-exceeded");  // a batch over the limit is never truncated
    CHECK(tooMany.error.details.value("limit").toString() == "maxBlocksPerInsert");
    CHECK(tooMany.error.details.value("actual").toInteger() == limits::kMaxBlocksPerInsert + 1);
    // Exactly the maximum is accepted.
    QJsonArray exact;
    for (int i = 0; i < limits::kMaxBlocksPerInsert; ++i) exact.append(codeBlock("y"));
    auto exactParams = HeadlessFixture::insertParams(id, handle, exact);
    CHECK(f.call("blocks.insert", exactParams).ok);
    f.store.savePageContentMarkdown(id, md);  // restore for the checks below
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, "not-a-handle", {codeBlock("x")}))) == "invalid-arguments");
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams("missing", handle, {codeBlock("x")}))) == "not-found");
    // A live handle never resolves on a closed page.
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, "bh1.ab12cd34ef56.1.some-block", {codeBlock("x")}))) == "stale-target");
    // Origin target without an origin: no capability to place it.
    const auto noOrigin = f.call("blocks.insert", {{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}}, {"blocks", QJsonArray{codeBlock("x")}}});
    CHECK(codeOf(noOrigin) == "permission-denied");
    // expectedRevision is checked in addition.
    auto withRevision = HeadlessFixture::insertParams(id, handle, {codeBlock("x")});
    withRevision.insert("expectedRevision", "r1-00000000000000000000000000000000");
    const auto wrong = f.call("blocks.insert", withRevision);
    CHECK(codeOf(wrong) == "stale-target");
    CHECK(wrong.error.details.value("currentRevision").toString() == revisionFor(id, md));
    CHECK(unchanged());
    withRevision.insert("expectedRevision", revisionFor(id, md));
    CHECK(f.call("blocks.insert", withRevision).ok);

    // Built-in pages are read-only.
    const auto builtIn = f.call("blocks.insert", HeadlessFixture::insertParams("default-template-variables", handle, {codeBlock("x")}));
    CHECK(codeOf(builtIn) == "read-only");
    // Capability.
    auto ctx = f.services->context(false);
    ctx.capabilities.remove(capability::kDocumentWrite);
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {codeBlock("x")}), &ctx)) == "permission-denied");
}

TEST_CASE("blocks.insert: the string limit counts UTF-8 bytes and a refusal never truncates", "[qml][application][live-document][headless-insert][limits]") {
    HeadlessFixture f;
    const auto id = f.newPage("first\n\nsecond");
    const auto md = f.store.getPageContentMarkdown(id);
    const auto handle = HeadlessFixture::handleFor(id, md, 0);

    // Exactly the limit, in two-byte characters: accepted and stored byte for byte.
    const QString atLimit(limits::kMaxStringBytes / 2, QChar(0x00E9));
    REQUIRE(atLimit.toUtf8().size() == limits::kMaxStringBytes);
    const auto ok = f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {codeBlock(atLimit)}));
    REQUIRE(ok.ok);
    zinc::ui::MarkdownBlocks codec;
    const auto stored = codec.parse(f.store.getPageContentMarkdown(id));
    REQUIRE(stored.size() == 3);
    CHECK(stored.at(1).toMap().value("content").toString() == atLimit);

    // One byte more: limit-exceeded before the document is touched.
    const auto md2 = f.store.getPageContentMarkdown(id);
    const auto handle2 = HeadlessFixture::handleFor(id, md2, 0);
    const auto tooBig = f.call("blocks.insert", HeadlessFixture::insertParams(id, handle2, {codeBlock(atLimit + QLatin1Char('a'))}));
    CHECK(codeOf(tooBig) == "limit-exceeded");
    CHECK(tooBig.error.details.value("limit").toString() == "maxStringBytes");
    CHECK(f.store.getPageContentMarkdown(id) == md2);
    // Characters under the limit by count but over it in bytes are refused as well.
    const QString wide(limits::kMaxStringBytes / 3 + 1, QChar(0x20AC));
    CHECK(wide.size() < limits::kMaxStringBytes);
    CHECK(codeOf(f.call("blocks.insert", HeadlessFixture::insertParams(id, handle2, {codeBlock(wide)}))) == "limit-exceeded");
    CHECK(f.store.getPageContentMarkdown(id) == md2);
}

TEST_CASE("blocks.insert: an API insertion is an ordinary local save for history and sync", "[qml][application][live-document][headless-insert][sync]") {
    HeadlessFixture f;
    const auto id = f.newPage("line1\nline2\nline3\nline4\nline5\n\nlast");
    // The creation is pending; mark it synced so the insertion is the only pending change.
    f.store.markPendingPagesSynced(f.store.getPendingPagesForSync());
    REQUIRE(f.store.getPendingPagesForSync().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(&f.store, "setPageHistoryDays", Q_ARG(QString, id), Q_ARG(int, 30)));
    const auto base = f.store.getPageContentMarkdown(id);
    const auto handle = HeadlessFixture::handleFor(id, base, 0);

    QSignalSpy changed(&f.store, &zinc::ui::DataStore::pageContentChanged);
    const auto r = f.call("blocks.insert", HeadlessFixture::insertParams(id, handle, {codeBlock("out \xC3\xA9\n")}));
    REQUIRE(r.ok);
    CHECK(changed.count() >= 1);
    const auto after = f.store.getPageContentMarkdown(id);
    REQUIRE(after != base);

    // Sync bookkeeping: one pending row whose patch rebuilds the new text from the old one.
    const auto pending = f.store.getPendingPagesForSync();
    REQUIRE(pending.size() == 1);
    const auto row = pending.constFirst().toMap();
    CHECK(row.value("pageId").toString() == id);
    if (row.contains("contentPatch")) {
        CHECK(zinc::ui::TextDiff::applyContentPatchStatic(base, row.value("contentPatch").toString()) == after);
    } else {
        CHECK(row.value("contentMarkdown").toString() == after);
    }
    // A peer applying the row converges (no divergence between what was saved and what is sent).
    f.store.markPendingPagesSynced(pending);
    CHECK(f.store.getPendingPagesForSync().isEmpty());

    // Page history sees the edit like any other save.
    QVariantList history;
    REQUIRE(QMetaObject::invokeMethod(&f.store, "capturePageHistory"));
    REQUIRE(QMetaObject::invokeMethod(&f.store, "getPageHistory", Q_RETURN_ARG(QVariantList, history), Q_ARG(QString, id)));
    CHECK(history.size() >= 1);
}

TEST_CASE("blocks.insert: a real file page is read-only and its file is untouched", "[qml][application][live-document][headless-insert][file-page]") {
    QTemporaryDir workspace, source;
    QFile file(source.filePath(QStringLiteral("notes.md")));
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write("# Notes\n\nbody\n");
    file.close();
    zinc::ui::DataStore store;
    if (!store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path()))) SKIP("workspace could not be opened");
    const auto documentId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(file.fileName()));
    REQUIRE_FALSE(documentId.isEmpty());
    const auto pageId = QStringLiteral("doc:") + documentId;
    REQUIRE_FALSE(store.getPage(pageId).isEmpty());
    const auto before = store.getPageContentMarkdown(pageId);

    zinc::ui::DataStoreServices services(store);
    Dispatcher dispatcher;
    const auto call = [&](const QString& method, const QJsonObject& params) {
        const QJsonObject req{{"apiVersion", 1}, {"id", "r1"}, {"method", method}, {"params", params}};
        return dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), services.context(false));
    };
    BlockHandle handle;
    handle.kind = BlockHandle::Kind::Headless;
    handle.revision = revisionFor(pageId, before);
    const auto r = call("blocks.insert", {{"pageId", pageId}, {"position", "after"},
                                           {"target", QJsonObject{{"kind", "block"}, {"handle", encodeBlockHandle(handle)}}},
                                           {"blocks", QJsonArray{codeBlock("x")}}});
    CHECK(codeOf(r) == "read-only");
    CHECK(r.error.details.value("reason").toString() == "file-page");
    CHECK(store.getPageContentMarkdown(pageId) == before);
    // The delete path gives the same classification.
    CHECK(codeOf(call("pages.delete", {{"pageId", pageId}})) == "read-only");
}
