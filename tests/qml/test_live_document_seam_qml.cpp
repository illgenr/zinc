// Tests of the live-document seam (docs/application-api-ownership.md). The first group
// characterizes the editor facts the live adapter relies on (an edit made through a hidden editor's
// BlockModel is one undo step and takes no focus, an open typing macro must be closed first,
// Markdown stores no block IDs, two editors on one page reconcile through storage only while clean).
// The second group, `[api-live]`, drives the production seam end to end: pages.get/export read
// unsaved text, blocks.insert goes through the editors (BlockEditor and MarkdownEditor) with the
// registry's authority rules, handles and epochs.
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>
#include <chrono>
#include <memory>

#include "application/Dispatcher.hpp"
#include "application/Envelope.hpp"
#include "application/Revision.hpp"
#include "ui/DataStore.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
}

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 1500) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        QTest::qWait(10);
    }
    return predicate();
}

// Two editors on the same page: `a` (visible, enabled) and `b` (a background tab's editor:
// hidden and disabled, as EditorTabCache leaves it).
struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QObject* a = nullptr;
    QObject* b = nullptr;

    QVariant call(const char* fn, const QVariant& arg = {}) {
        QVariant out;
        if (arg.isValid())
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, arg));
        else
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out));
        return out;
    }
};

std::unique_ptr<Host> makeHost() {
    registerTypesOnce();
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480; height: 640; visible: true\n"
        "    property alias a: edA\n"
        "    property alias b: edB\n"
        "    function ed(which) { return which === 'b' ? edB : edA }\n"
        "    function seed(markdown) {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.applyPageUpdates([{ pageId: 'p1', title: 'P', parentId: '', depth: 0,\n"
        "            sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: markdown }])\n"
        "        edA.loadPage('p1'); edB.loadPage('p1')\n"
        "        edB.visible = false; edB.enabled = false\n"
        "        return true\n"
        "    }\n"
        // What the live adapter does: close any typing macro, one macro, then the normal save path.
        "    function apiInsertAfter(args) {\n"
        "        const e = ed(args.which)\n"
        "        e.finalizeTypingMacro()\n"
        "        const idx = e.blockIndexForId(args.afterId)\n"
        "        if (idx < 0) return ''\n"
        "        const id = 'api-' + Math.random()\n"
        "        e.blocksModel.beginUndoMacro('API insert')\n"
        "        e.blocksModel.insert(idx + 1, { blockId: id, blockType: 'code', content: args.text,\n"
        "            depth: 0, checked: false, collapsed: false, language: '', headingLevel: 0 })\n"
        "        e.blocksModel.endUndoMacro()\n"
        "        e.scheduleAutosave()\n"
        "        return id\n"
        "    }\n"
        // The production edit path (BlockEditor.applyDocumentEdit): remaps the editor's row-index state.
        "    function apiInsertViaEditor(args) {\n"
        "        const e = ed(args.which)\n"
        "        const id = 'api-' + Math.random()\n"
        "        const ok = e.applyDocumentEdit({ kind: 'insertAfter', afterBlockId: args.afterId, blocks: [\n"
        "            { blockId: id, blockType: 'code', content: args.text, depth: 0, checked: false,\n"
        "              collapsed: false, language: '', headingLevel: 0 }] })\n"
        "        return ok ? id : ''\n"
        "    }\n"
        "    function storedMarkdown() { return DataStore.getPageContentMarkdown('p1') }\n"
        "    function ids(which) {\n"
        "        const e = ed(which); const out = []\n"
        "        for (let i = 0; i < e.blocksModel.count; i++) out.push(e.blocksModel.get(i).blockId)\n"
        "        return out\n"
        "    }\n"
        "    function contents(which) {\n"
        "        const e = ed(which); const out = []\n"
        "        for (let i = 0; i < e.blocksModel.count; i++) out.push(e.blocksModel.get(i).content)\n"
        "        return out\n"
        "    }\n"
        "    BlockEditor { id: edA; anchors.fill: parent }\n"
        "    BlockEditor { id: edB; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LiveDocumentSeamHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->a = host->root->property("a").value<QObject*>();
    host->b = host->root->property("b").value<QObject*>();
    qobject_cast<QQuickWindow*>(host->root.get())->show();
    return host;
}

int undoIndex(QObject* editor) {
    int out = -1;
    QMetaObject::invokeMethod(editor->property("blocksModel").value<QObject*>(), "undoIndex",
                              Q_RETURN_ARG(int, out));
    return out;
}

QObject* model(QObject* editor) { return editor->property("blocksModel").value<QObject*>(); }

} // namespace

TEST_CASE("Live seam: an insertion into a hidden editor is one undo step, unfocused",
          "[qml][live-document]") {
    auto host = makeHost();
    host->call("seed", QStringLiteral("first\n\nsecond"));
    REQUIRE(waitUntil([&] { return model(host->b)->property("count").toInt() == 2; }));
    REQUIRE_FALSE(host->b->property("visible").toBool());

    const auto firstId = host->call("ids", QStringLiteral("b")).toList().first();
    const int before = undoIndex(host->b);
    QVariantMap args{{"which", "b"}, {"afterId", firstId}, {"text", "line1\nline2 é"}};
    const auto id = host->call("apiInsertAfter", args).toString();
    REQUIRE_FALSE(id.isEmpty());

    CHECK(model(host->b)->property("count").toInt() == 3);
    CHECK(undoIndex(host->b) == before + 1);          // exactly one step
    CHECK_FALSE(host->b->property("activeFocus").toBool());
    CHECK(host->b->property("dirty").toBool());       // normal dirty/autosave path
    CHECK(host->call("ids", QStringLiteral("b")).toList().at(1).toString() == id);

    QMetaObject::invokeMethod(model(host->b), "undo");
    CHECK(model(host->b)->property("count").toInt() == 2);
    QMetaObject::invokeMethod(model(host->b), "redo");
    CHECK(model(host->b)->property("count").toInt() == 3);

    QVariant ok;
    QMetaObject::invokeMethod(host->b, "flushIfDirty", Q_RETURN_ARG(QVariant, ok));
    CHECK(ok.toBool());
    CHECK_FALSE(host->b->property("dirty").toBool());
}

TEST_CASE("Live seam: an open typing macro swallows an insertion unless closed first",
          "[qml][live-document]") {
    auto host = makeHost();
    host->call("seed", QStringLiteral("first"));
    REQUIRE(waitUntil([&] { return model(host->a)->property("count").toInt() == 1; }));

    QMetaObject::invokeMethod(host->a, "beginTypingMacro", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
    const int before = undoIndex(host->a);
    // Inserting without finalizeTypingMacro() nests the edit inside the "Typing" macro.
    QMetaObject::invokeMethod(model(host->a), "beginUndoMacro", Q_ARG(QString, "API insert"));
    const QVariantMap row{{"blockType", "paragraph"}, {"content", "x"}};
    QMetaObject::invokeMethod(model(host->a), "insert", Q_ARG(int, 1), Q_ARG(QVariantMap, row));
    QMetaObject::invokeMethod(model(host->a), "endUndoMacro");
    CHECK(undoIndex(host->a) == before);              // nothing committed yet: macro still open
    QMetaObject::invokeMethod(host->a, "finalizeTypingMacro");
    CHECK(undoIndex(host->a) == before + 1);          // typing and insertion are one undo step
}

TEST_CASE("Live seam: block IDs are per load, not stored", "[qml][live-document]") {
    auto host = makeHost();
    host->call("seed", QStringLiteral("first\n\nsecond"));
    REQUIRE(waitUntil([&] { return model(host->a)->property("count").toInt() == 2; }));
    // Two editors loaded from the same Markdown disagree on every ID.
    const auto idsA = host->call("ids", QStringLiteral("a")).toList();
    const auto idsB = host->call("ids", QStringLiteral("b")).toList();
    REQUIRE(idsA.size() == 2);
    REQUIRE(idsB.size() == 2);
    CHECK(idsA.at(0) != idsB.at(0));
    CHECK(idsA.at(1) != idsB.at(1));
    // A reload of the same editor regenerates them.
    QMetaObject::invokeMethod(host->a, "loadFromMarkdown", Q_ARG(QVariant, QStringLiteral("first\n\nsecond")));
    CHECK(host->call("ids", QStringLiteral("a")).toList() != idsA);
}

TEST_CASE("Live seam: a clean second editor adopts a saved insertion and renumbers every ID",
          "[qml][live-document]") {
    auto host = makeHost();
    host->call("seed", QStringLiteral("first\n\nsecond"));
    REQUIRE(waitUntil([&] { return model(host->a)->property("count").toInt() == 2; }));
    // Make B visible so it merges storage changes (a hidden editor only marks itself pending).
    host->b->setProperty("visible", true);
    host->b->setProperty("enabled", true);
    const auto idsBBefore = host->call("ids", QStringLiteral("b")).toList();
    const auto firstA = host->call("ids", QStringLiteral("a")).toList().first();
    host->call("apiInsertAfter", QVariantMap{{"which", "a"}, {"afterId", firstA}, {"text", "new"}});
    QVariant ok;
    QMetaObject::invokeMethod(host->a, "flushIfDirty", Q_RETURN_ARG(QVariant, ok));
    REQUIRE(ok.toBool());
    REQUIRE(waitUntil([&] { return model(host->b)->property("count").toInt() == 3; }));
    const auto idsBAfter = host->call("ids", QStringLiteral("b")).toList();
    // Shape changed, so B did a full reload: no ID survived.
    for (const auto& id : idsBBefore) CHECK_FALSE(idsBAfter.contains(id));
}

TEST_CASE("Live seam: a dirty editor is not protected from another editor's later save today",
          "[qml][live-document][characterization]") {
    // Documents the hazard the API must never add to: B has unsaved text, A saves, B's next save
    // wins and A's insertion is gone. API writes therefore must refuse (document-busy) while
    // any other live copy of the page is dirty.
    auto host = makeHost();
    host->call("seed", QStringLiteral("first"));
    REQUIRE(waitUntil([&] { return model(host->a)->property("count").toInt() == 1; }));
    QMetaObject::invokeMethod(model(host->b), "setProperty", Q_ARG(int, 0), Q_ARG(QString, "content"),
                              Q_ARG(QVariant, QStringLiteral("first edited in B")));
    QMetaObject::invokeMethod(host->b, "scheduleAutosave");
    REQUIRE(host->b->property("dirty").toBool());
    const auto firstA = host->call("ids", QStringLiteral("a")).toList().first();
    host->call("apiInsertAfter", QVariantMap{{"which", "a"}, {"afterId", firstA}, {"text", "from A"}});
    QVariant ok;
    QMetaObject::invokeMethod(host->a, "flushIfDirty", Q_RETURN_ARG(QVariant, ok));
    QMetaObject::invokeMethod(host->b, "flushIfDirty", Q_RETURN_ARG(QVariant, ok));
    // B overwrote A's save: the saved page holds B's text and not A's inserted block.
    QVariant saved;
    QMetaObject::invokeMethod(host->root.get(), "storedMarkdown", Q_RETURN_ARG(QVariant, saved));
    CHECK(saved.toString().contains("first edited in B"));
    CHECK_FALSE(saved.toString().contains("from A"));
}

TEST_CASE("Live seam: an insertion above the caret remaps index-based editor state",
          "[qml][live-document]") {
    // BlockEditor tracks the caret block as an index (currentBlockIndex) and its cursor undo entries
    // as indices. applyDocumentEdit shifts them with the rows (this was a characterization of the
    // stale state before milestone 1 part B).
    auto host = makeHost();
    host->call("seed", QStringLiteral("first\n\nsecond"));
    REQUIRE(waitUntil([&] { return model(host->a)->property("count").toInt() == 2; }));
    QMetaObject::invokeMethod(host->a, "focusBlockAt", Q_ARG(QVariant, 1), Q_ARG(QVariant, 0));
    REQUIRE(waitUntil([&] { return host->a->property("currentBlockIndex").toInt() == 1; }));
    const auto idsBefore = host->call("ids", QStringLiteral("a")).toList();
    REQUIRE_FALSE(host->call("apiInsertViaEditor", QVariantMap{{"which", "a"}, {"afterId", idsBefore.first()}, {"text", "new"}}).toString().isEmpty());
    QTest::qWait(50);
    const auto idsAfter = host->call("ids", QStringLiteral("a")).toList();
    REQUIRE(idsAfter.size() == 3);
    CHECK(idsAfter.at(2) == idsBefore.at(1));                          // "second" moved to row 2
    CHECK(host->a->property("currentBlockIndex").toInt() == 2);        // and the caret block follows it
}

// ===================================================================================================
// [api-live]: the production seam (registry, bridges, LiveDocumentAdapter, blocks.insert).
// ===================================================================================================

namespace {

using namespace zinc::application;

// Three editors of one page: block editors `a` (visible) and `b` (a background tab: hidden and
// disabled, as EditorTabCache leaves it) and a Markdown editor `m`. Nothing is loaded until asked.
struct ApiHost {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QObject* a = nullptr;
    QObject* b = nullptr;
    QObject* m = nullptr;
    zinc::ui::DataStore* store = nullptr;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    Dispatcher dispatcher;

    QVariant call(const char* fn, const QVariant& arg = {}, const QVariant& arg2 = {}) {
        QVariant out;
        if (arg2.isValid())
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, arg), Q_ARG(QVariant, arg2));
        else if (arg.isValid())
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, arg));
        else
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out));
        return out;
    }
    QObject* editor(const QString& which) const { return which == "b" ? b : which == "m" ? m : a; }
    QObject* blockModel(const QString& which) const { return editor(which)->property("blocksModel").value<QObject*>(); }
    int count(const QString& which) const { return blockModel(which)->property("count").toInt(); }
    bool dirty(const QString& which) const { return editor(which)->property("dirty").toBool(); }
    QString stored() const { return store->getPageContentMarkdown(QStringLiteral("p1")); }

    void seed(const QString& markdown) {
        call("seedPage", markdown);
    }
    void load(const QString& which) { call("load", which); }
    void background(const QString& which) {
        editor(which)->setProperty("visible", false);
        editor(which)->setProperty("enabled", false);
    }
    // Makes a block-mode editor dirty the way typing does: a model edit plus autosave.
    void type(const QString& which, int row, const QString& text) {
        QMetaObject::invokeMethod(blockModel(which), "setProperty", Q_ARG(int, row), Q_ARG(QString, "content"), Q_ARG(QVariant, text));
        QMetaObject::invokeMethod(editor(which), "scheduleAutosave");
    }
    QString blockId(const QString& which, int row) const {
        QString id;
        QMetaObject::invokeMethod(blockModel(which), "blockId", Q_RETURN_ARG(QString, id), Q_ARG(int, row));
        return id;
    }
    QString blockHandle(const QString& which, int row) const {
        QVariant out;
        QMetaObject::invokeMethod(editor(which), "documentHandleForBlock", Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, blockId(which, row)));
        return out.toString();
    }
    QString textHandle(int ordinal) const {
        QVariant out;
        QMetaObject::invokeMethod(m, "documentHandleForOrdinal", Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, ordinal));
        return out.toString();
    }
    int undoIdx(const QString& which) const { return undoIndex(editor(which)); }

    ResponseEnvelope request(const QString& method, const QJsonObject& params, const std::optional<Origin>& origin = std::nullopt) {
        const QJsonObject req{{"apiVersion", 1}, {"id", "r1"}, {"method", method}, {"params", params}};
        auto ctx = services->context(false);
        ctx.origin = origin;
        return dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), ctx);
    }
    // blocks.insert after the origin block `handle` of page p1.
    ResponseEnvelope insertAtOrigin(const QString& handle, const QJsonArray& blocks, bool flush = false) {
        QJsonObject params{{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}}, {"blocks", blocks}};
        if (flush) params.insert("flush", true);
        Origin origin;
        origin.pageId = QStringLiteral("p1");
        origin.blockHandle = handle;
        return request(QStringLiteral("blocks.insert"), params, origin);
    }
};

std::unique_ptr<ApiHost> makeApiHost() {
    registerTypesOnce();
    auto host = std::make_unique<ApiHost>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480; height: 640; visible: true\n"
        "    property alias a: edA\n"
        "    property alias b: edB\n"
        "    property alias m: edM\n"
        "    function ed(which) { return which === 'b' ? edB : which === 'm' ? edM : edA }\n"
        "    function seedPage(markdown) {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.applyPageUpdates([{ pageId: 'p1', title: 'P', parentId: '', depth: 0,\n"
        "            sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: markdown }])\n"
        "        return true\n"
        "    }\n"
        "    function load(which) { return ed(which).loadPage('p1') }\n"
        "    function serialized(which) { return ed(which).blocksModel.serializeContentToMarkdown() }\n"
        "    function liveTextOf(which) { return ed(which).liveText() }\n"
        "    BlockEditor { id: edA; anchors.fill: parent }\n"
        "    BlockEditor { id: edB; anchors.fill: parent }\n"
        "    MarkdownEditor { id: edM; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ApiHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->a = host->root->property("a").value<QObject*>();
    host->b = host->root->property("b").value<QObject*>();
    host->m = host->root->property("m").value<QObject*>();
    qobject_cast<QQuickWindow*>(host->root.get())->show();
    host->store = zinc::ui::DataStore::create(&host->engine, nullptr);
    host->services = std::make_unique<zinc::ui::DataStoreServices>(*host->store, &zinc::ui::LiveDocumentRegistry::instance());
    return host;
}

QString codeOf(const ResponseEnvelope& r) { return r.ok ? QString() : codeString(r.error.code); }
QString reasonOf(const ResponseEnvelope& r) { return r.error.details.value("reason").toString(); }
QJsonObject codeBlock(const QString& text, const QString& language = {}) {
    return QJsonObject{{"type", "code"}, {"text", text}, {"language", language}};
}
QString contentOf(QObject* blockModel, int row) {
    QVariantMap map;
    QMetaObject::invokeMethod(blockModel, "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
    return map.value("content").toString();
}

} // namespace

TEST_CASE("API live: pages.get and pages.export read unsaved edits in block mode", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    REQUIRE(waitUntil([&] { return h->count("a") == 2; }));
    CHECK(zinc::ui::LiveDocumentRegistry::instance().endpointCount() == 1);

    const auto clean = h->request("pages.get", {{"pageId", "p1"}});
    REQUIRE(clean.ok);
    CHECK(clean.result.value("markdown").toString() == "first\n\nsecond");
    CHECK(clean.result.value("page").toObject().value("revision").toString() == revisionFor("p1", "first\n\nsecond"));

    h->type("a", 0, "first EDITED");
    REQUIRE(h->dirty("a"));
    const auto live = h->request("pages.get", {{"pageId", "p1"}});
    REQUIRE(live.ok);
    CHECK(live.result.value("markdown").toString() == "first EDITED\n\nsecond\n");
    CHECK(live.result.value("page").toObject().value("revision").toString() == revisionFor("p1", "first EDITED\n\nsecond\n"));
    CHECK(h->stored() == "first\n\nsecond");  // nothing saved yet
    const auto exported = h->request("pages.export", {{"pageId", "p1"}});
    REQUIRE(exported.ok);
    CHECK(exported.result.value("content").toString() == "first EDITED\n\nsecond\n");
    CHECK(exported.result.value("revision").toString() == live.result.value("page").toObject().value("revision").toString());

    // Saving does not change the token (a clean copy hashes what it saved).
    QVariant ok;
    QMetaObject::invokeMethod(h->a, "flushIfDirty", Q_RETURN_ARG(QVariant, ok));
    REQUIRE(ok.toBool());
    const auto saved = h->request("pages.get", {{"pageId", "p1"}});
    CHECK(saved.result.value("page").toObject().value("revision").toString() == live.result.value("page").toObject().value("revision").toString());
    CHECK(h->stored() == "first EDITED\n\nsecond\n");
}

TEST_CASE("API live: pages.get and pages.export read unsaved edits in Markdown mode", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("m");
    CHECK(zinc::ui::LiveDocumentRegistry::instance().endpointCount() == 1);
    QMetaObject::invokeMethod(h->m, "replaceRange", Q_ARG(QVariant, 0), Q_ARG(QVariant, 5), Q_ARG(QVariant, QStringLiteral("first EDITED")), Q_ARG(QVariant, QVariant()));
    REQUIRE(waitUntil([&] { return h->dirty("m"); }));
    const auto live = h->request("pages.get", {{"pageId", "p1"}});
    REQUIRE(live.ok);
    CHECK(live.result.value("markdown").toString() == "first EDITED\n\nsecond");
    CHECK(live.result.value("page").toObject().value("revision").toString() == revisionFor("p1", "first EDITED\n\nsecond"));
    CHECK(h->stored() == "first\n\nsecond");
    const auto exported = h->request("pages.export", {{"pageId", "p1"}, {"format", "markdown"}});
    CHECK(exported.result.value("content").toString() == "first EDITED\n\nsecond\n");
}

TEST_CASE("API live: an insertion in a background tab is one undo step and persists through autosave", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    h->load("b");
    h->background("b");
    REQUIRE(waitUntil([&] { return h->count("a") == 2 && h->count("b") == 2; }));
    REQUIRE(zinc::ui::LiveDocumentRegistry::instance().endpointCount() == 2);
    const auto focusedBefore = h->a->property("activeFocus").toBool();

    const int undoBefore = h->undoIdx("b");
    const QString text = QString::fromUtf8("line 1\nline 2 with ```fence```\n\n\xC3\xA9 \xF0\x9F\x98\x80\n");
    const auto r = h->insertAtOrigin(h->blockHandle("b", 0), {codeBlock(text, "py"), QJsonObject{{"type", "paragraph"}, {"text", "tail"}}});
    REQUIRE(r.ok);
    CHECK(r.result.value("durability").toString() == "accepted");
    CHECK(r.result.value("inserted").toArray().size() == 2);

    CHECK(h->count("b") == 4);
    CHECK(h->undoIdx("b") == undoBefore + 1);                       // one undo step for the whole batch
    CHECK(h->dirty("b"));
    CHECK_FALSE(h->b->property("activeFocus").toBool());           // no focus taken
    CHECK(h->a->property("activeFocus").toBool() == focusedBefore);
    CHECK_FALSE(h->b->property("visible").toBool());               // no tab or visibility change
    CHECK(h->count("a") == 2);                                      // the other copy follows through storage
    CHECK(contentOf(h->blockModel("b"), 1) == text);                // exact text, in the editor's own row
    CHECK(r.result.value("revision").toString() == revisionFor("p1", h->call("serialized", "b").toString()));
    CHECK(h->stored() == "first\n\nsecond");                        // accepted, not yet persisted

    // The user's Ctrl+Z in that editor removes the whole insertion; Ctrl+Y restores it.
    QMetaObject::invokeMethod(h->blockModel("b"), "undo");
    CHECK(h->count("b") == 2);
    QMetaObject::invokeMethod(h->blockModel("b"), "redo");
    CHECK(h->count("b") == 4);

    // Autosave persists it and the other copy converges.
    REQUIRE(waitUntil([&] { return !h->dirty("b"); }, 4000));
    CHECK(h->stored().contains("```py\nline 1"));
    zinc::ui::MarkdownBlocks codec;
    const auto blocks = codec.parse(h->stored());
    REQUIRE(blocks.size() == 4);
    CHECK(blocks.at(1).toMap().value("content").toString() == text);
    CHECK(blocks.at(1).toMap().value("language").toString() == "py");
}

TEST_CASE("API live: flush persists immediately, and a failed save keeps the edit applied", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("b");
    h->background("b");
    REQUIRE(waitUntil([&] { return h->count("b") == 2; }));
    const auto r = h->insertAtOrigin(h->blockHandle("b", 1), {codeBlock("echo hi")}, true);
    REQUIRE(r.ok);
    CHECK(r.result.value("durability").toString() == "persisted");
    CHECK_FALSE(h->dirty("b"));
    CHECK(h->stored().contains("```\necho hi\n```"));
    CHECK(r.result.value("revision").toString() == revisionFor("p1", h->stored()));

    // A read-only editor never gets this far: the insert is refused with the page untouched.
    h->b->setProperty("readOnly", true);
    const auto refused = h->insertAtOrigin(h->blockHandle("b", 0), {codeBlock("x")});
    CHECK(codeOf(refused) == "read-only");
    CHECK(h->count("b") == 3);
}

TEST_CASE("API live: an open typing macro is closed first so the insertion is its own undo step", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    REQUIRE(waitUntil([&] { return h->count("a") == 2; }));
    const auto handle = h->blockHandle("a", 0);
    const int before = h->undoIdx("a");
    QMetaObject::invokeMethod(h->a, "beginTypingMacro", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
    QMetaObject::invokeMethod(h->blockModel("a"), "setProperty", Q_ARG(int, 0), Q_ARG(QString, "content"), Q_ARG(QVariant, QStringLiteral("typed")));
    REQUIRE(h->insertAtOrigin(handle, {codeBlock("api")}).ok);
    CHECK(h->undoIdx("a") == before + 2);                           // the typing step and the API step
    QMetaObject::invokeMethod(h->blockModel("a"), "undo");
    CHECK(h->count("a") == 2);                                      // only the insertion went away
    CHECK(contentOf(h->blockModel("a"), 0) == "typed");
}

TEST_CASE("API live: Markdown mode splices bytes into the text area as one undo step", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("# Title\n\nfirst paragraph\n\n- list item\n");
    h->load("m");
    h->background("m");
    const QString before = h->call("liveTextOf", "m").toString();
    REQUIRE(before == "# Title\n\nfirst paragraph\n\n- list item\n");
    QMetaObject::invokeMethod(h->m, "parseMarkdownForCursorSync");
    const auto handle = h->textHandle(1);  // "first paragraph"
    REQUIRE_FALSE(handle.isEmpty());

    Origin origin;
    origin.pageId = "p1";
    origin.blockHandle = handle;
    const QString text = "a\n```\nb\n";
    const auto r = h->request("blocks.insert", {{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}}, {"blocks", QJsonArray{codeBlock(text, "c++")}}}, origin);
    REQUIRE(r.ok);
    CHECK(r.result.value("durability").toString() == "accepted");
    const QString after = h->call("liveTextOf", "m").toString();
    const QString expected = "# Title\n\nfirst paragraph\n\n````c++\na\n```\nb\n\n````\n\n- list item\n";
    CHECK(after == expected);
    CHECK(h->dirty("m"));
    CHECK(h->stored() == before);
    CHECK(r.result.value("revision").toString() == revisionFor("p1", expected));
    CHECK(r.result.value("inserted").toArray().size() == 1);

    // One undo in the text area's own stack removes it.
    auto* area = h->m->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE(area);
    QMetaObject::invokeMethod(area, "undo");
    CHECK(h->call("liveTextOf", "m").toString() == before);

    // A handle is valid for one exact text state: the insertion above expired it.
    const auto stale = h->request("blocks.insert", {{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}}, {"blocks", QJsonArray{codeBlock("x")}}}, origin);
    CHECK(codeOf(stale) == "stale-target");
    CHECK(reasonOf(stale) == "revision-changed");
}

TEST_CASE("API live: two dirty copies are document-busy and nothing is written", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    h->load("b");
    h->background("b");
    REQUIRE(waitUntil([&] { return h->count("a") == 2 && h->count("b") == 2; }));
    h->type("a", 0, "first from a");
    h->type("b", 0, "first from b");
    REQUIRE(h->dirty("a"));
    REQUIRE(h->dirty("b"));

    const auto handle = h->blockHandle("b", 0);
    const auto busy = h->insertAtOrigin(handle, {codeBlock("x")});
    CHECK(codeOf(busy) == "document-busy");
    CHECK(reasonOf(busy) == "competing-dirty-copies");
    CHECK(busy.error.details.value("copies").toInt() == 2);
    CHECK(codeOf(h->request("pages.get", {{"pageId", "p1"}})) == "document-busy");
    CHECK(h->count("a") == 2);
    CHECK(h->count("b") == 2);
    CHECK(h->stored() == "first\n\nsecond");
}

TEST_CASE("API live: one dirty copy owns the page; a handle of another copy is refused", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    h->load("b");
    h->background("b");
    REQUIRE(waitUntil([&] { return h->count("a") == 2 && h->count("b") == 2; }));
    h->type("a", 0, "first typed");
    REQUIRE(h->dirty("a"));
    REQUIRE_FALSE(h->dirty("b"));

    // b is clean but a holds the user's unsaved text: an edit through b would be overwritten by a's save.
    const auto viaClean = h->insertAtOrigin(h->blockHandle("b", 0), {codeBlock("x")});
    CHECK(codeOf(viaClean) == "document-busy");
    CHECK(reasonOf(viaClean) == "other-copy-owns-page");
    CHECK(h->count("a") == 2);
    CHECK(h->count("b") == 2);

    // Through the dirty copy it works and keeps the user's text.
    REQUIRE(h->insertAtOrigin(h->blockHandle("a", 0), {codeBlock("x")}).ok);
    CHECK(h->count("a") == 3);
    CHECK(contentOf(h->blockModel("a"), 0) == "first typed");
    // Reads come from the dirty copy.
    CHECK(h->request("pages.get", {{"pageId", "p1"}}).result.value("markdown").toString().contains("first typed"));
}

TEST_CASE("API live: a rebuilt or reloaded editor expires its handles", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("b");
    h->background("b");
    REQUIRE(waitUntil([&] { return h->count("b") == 2; }));

    // Handle of a row stays valid across unrelated edits (typing, a same-shape storage merge) ...
    const auto handle = h->blockHandle("b", 0);
    h->type("b", 1, "second typed");
    REQUIRE(h->insertAtOrigin(handle, {codeBlock("one")}).ok);
    QVariant ok;
    QMetaObject::invokeMethod(h->b, "flushIfDirty", Q_RETURN_ARG(QVariant, ok));
    QMetaObject::invokeMethod(h->blockModel("b"), "replaceMarkdownContentIfBlockShapeUnchanged", Q_RETURN_ARG(bool, *reinterpret_cast<bool*>(&ok)),
                              Q_ARG(QString, QString("first\n\n```\none\n```\n\nsecond edited elsewhere\n")));
    REQUIRE(h->insertAtOrigin(handle, {codeBlock("two")}).ok);

    // ... but a wholesale load bumps the epoch: handle-expired.
    QMetaObject::invokeMethod(h->b, "loadFromMarkdown", Q_ARG(QVariant, QStringLiteral("first\n\nsecond")));
    const auto expired = h->insertAtOrigin(handle, {codeBlock("three")});
    CHECK(codeOf(expired) == "stale-target");
    CHECK(reasonOf(expired) == "handle-expired");

    // A rebuilt editor (loadPage again, as in a pop-out) has a new registration: page-closed.
    const auto fresh = h->blockHandle("b", 0);
    h->load("b");
    REQUIRE(waitUntil([&] { return h->count("b") >= 2; }));
    const auto closed = h->insertAtOrigin(fresh, {codeBlock("four")});
    CHECK(codeOf(closed) == "stale-target");
    CHECK(reasonOf(closed) == "page-closed");

    // A destroyed editor leaves no endpoint: the page is edited headlessly, but the old live handle is
    // never resolved against anything (no insertion by position or text).
    const auto last = h->blockHandle("b", 0);
    QMetaObject::invokeMethod(h->b, "clearPage");
    CHECK(zinc::ui::LiveDocumentRegistry::instance().endpointCount() == 0);
    const auto gone = h->insertAtOrigin(last, {codeBlock("five")});
    CHECK(codeOf(gone) == "stale-target");
    CHECK(reasonOf(gone) == "page-closed");
    CHECK(h->stored().contains("five") == false);
}

TEST_CASE("API live: a deleted origin block and a stale revision are refused", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    REQUIRE(waitUntil([&] { return h->count("a") == 2; }));
    const auto handle = h->blockHandle("a", 1);
    // Typing elsewhere (even a changed revision) does not stale the origin.
    h->type("a", 0, "first changed");
    REQUIRE(h->insertAtOrigin(handle, {codeBlock("ok")}).ok);

    // expectedRevision is checked in addition.
    const auto params = QJsonObject{{"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}},
                                    {"expectedRevision", "r1-00000000000000000000000000000000"}, {"blocks", QJsonArray{codeBlock("x")}}};
    Origin origin;
    origin.pageId = "p1";
    origin.blockHandle = handle;
    const auto wrong = h->request("blocks.insert", params, origin);
    CHECK(codeOf(wrong) == "stale-target");
    CHECK(reasonOf(wrong) == "revision-changed");
    CHECK_FALSE(wrong.error.details.value("currentRevision").toString().isEmpty());

    // Deleting the origin block expires the handle.
    QMetaObject::invokeMethod(h->blockModel("a"), "remove", Q_ARG(int, 1), Q_ARG(int, 1));
    const auto deleted = h->insertAtOrigin(handle, {codeBlock("y")});
    CHECK(codeOf(deleted) == "stale-target");
    CHECK(reasonOf(deleted) == "block-deleted");
}

TEST_CASE("API live: moving the origin block keeps its identity; the insertion follows the block, not the row", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("one\n\ntwo\n\nthree");
    h->load("a");
    REQUIRE(waitUntil([&] { return h->count("a") == 3; }));
    const auto handle = h->blockHandle("a", 1);  // "two"
    // The user drags "two" to the top: same epoch, same block ID.
    QMetaObject::invokeMethod(h->blockModel("a"), "moveBlock", Q_ARG(int, 1), Q_ARG(int, 0));
    REQUIRE(contentOf(h->blockModel("a"), 0) == "two");
    const auto r = h->insertAtOrigin(handle, {codeBlock("out")});
    REQUIRE(r.ok);
    REQUIRE(h->count("a") == 4);
    CHECK(contentOf(h->blockModel("a"), 0) == "two");
    CHECK(contentOf(h->blockModel("a"), 1) == "out");
    CHECK(contentOf(h->blockModel("a"), 2) == "one");
    CHECK(contentOf(h->blockModel("a"), 3) == "three");
}

TEST_CASE("API live: an insertion next to a composing block does not disturb the composition (decision: allowed)", "[qml][live-document][api-live][ime]") {
    auto h = makeApiHost();
    h->seed("first\n\nsecond");
    h->load("a");
    REQUIRE(waitUntil([&] { return h->count("a") == 2; }));
    auto* window = qobject_cast<QQuickWindow*>(h->root.get());
    window->requestActivate();
    QTest::qWait(200);
    QMetaObject::invokeMethod(h->editor("a"), "focusBlockAt", Q_ARG(QVariant, 0), Q_ARG(QVariant, 5));
    QTest::qWait(200);
    auto* item = window->activeFocusItem();
    REQUIRE(item);
    INFO("focus item: " << item->metaObject()->className());
    const auto handle = h->blockHandle("a", 0);

    // The user is mid-composition in "first": the preedit lives in the TextEdit, not in the model.
    QList<QInputMethodEvent::Attribute> attributes{{QInputMethodEvent::Cursor, 2, 1, QVariant()}};
    QInputMethodEvent preedit(QStringLiteral("ni"), attributes);
    QCoreApplication::sendEvent(item, &preedit);
    QTest::qWait(30);
    REQUIRE(item->property("inputMethodComposing").toBool());
    const auto modelBefore = contentOf(h->blockModel("a"), 0);

    const auto r = h->insertAtOrigin(handle, {codeBlock("out")});
    REQUIRE(r.ok);
    QTest::qWait(30);
    CHECK(h->count("a") == 3);
    CHECK(contentOf(h->blockModel("a"), 1) == "out");
    // The composition is still open in the same item and the text under it is unchanged.
    CHECK(window->activeFocusItem() == item);
    CHECK(item->property("inputMethodComposing").toBool());
    CHECK(contentOf(h->blockModel("a"), 0) == modelBefore);

    // Committing the conversion ends the composition in the block that was being edited (the offscreen
    // platform does not insert the committed text, so only the state is asserted).
    QInputMethodEvent commit;
    commit.setCommitString(QStringLiteral("\xE3\x81\xAB"));
    QCoreApplication::sendEvent(item, &commit);
    QTest::qWait(30);
    CHECK_FALSE(item->property("inputMethodComposing").toBool());
    CHECK(item->property("text").toString().startsWith("first"));
    CHECK(contentOf(h->blockModel("a"), 1) == "out");
}

TEST_CASE("API live: read-only, built-in and file pages are rejected", "[qml][live-document][api-live]") {
    auto h = makeApiHost();
    h->seed("first");
    // Built-in page: rejected by the page record before any editor or storage is touched.
    const auto builtIn = h->request("blocks.insert", {{"pageId", "default-template-variables"}, {"position", "after"},
                                                       {"target", QJsonObject{{"kind", "block"}, {"handle", "bh1.h.r1-00000000000000000000000000000000.0"}}},
                                                       {"blocks", QJsonArray{codeBlock("x")}}});
    CHECK(codeOf(builtIn) == "read-only");
    CHECK(reasonOf(builtIn) == "built-in");
    // File page ids are read-only through the API as well.
    const auto file = h->request("blocks.insert", {{"pageId", "doc:nope"}, {"position", "after"},
                                                    {"target", QJsonObject{{"kind", "block"}, {"handle", "bh1.h.r1-00000000000000000000000000000000.0"}}},
                                                    {"blocks", QJsonArray{codeBlock("x")}}});
    CHECK(codeOf(file) == "not-found");
    // Origin from another page: refused as invalid.
    h->load("a");
    Origin origin;
    origin.pageId = "p1";
    origin.blockHandle = h->blockHandle("a", 0);
    const auto mismatch = h->request("blocks.insert", {{"pageId", "other"}, {"position", "after"}, {"target", QJsonObject{{"kind", "origin"}}}, {"blocks", QJsonArray{codeBlock("x")}}}, origin);
    CHECK(codeOf(mismatch) == "invalid-arguments");
    // The registry belongs to this workspace only.
    zinc::ui::LiveDocumentRegistry::instance().clear();
    CHECK(zinc::ui::LiveDocumentRegistry::instance().endpointCount() == 0);
}
