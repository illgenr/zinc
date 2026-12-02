// Comprehensive tests for Milestone 5 Slice 1 of plan/application-api.md:
// blocks.list, blocks.update, blocks.delete, blocks.move, pages.setMarkdown,
// notebooks.rename, pages.rename, and pages.open — across headless service,
// live BlockEditor, live MarkdownEditor, local IPC, and Scheme (Biwa REPL & extension commands).
#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <memory>
#include <vector>

#include "application/BlockHandle.hpp"
#include "application/Dispatcher.hpp"
#include "application/Endpoint.hpp"
#include "application/Envelope.hpp"
#include "application/Frame.hpp"
#include "application/Operations.hpp"
#include "application/Revision.hpp"
#include "application/Schema.hpp"
#include "ui/DataStore.hpp"
#include "ui/ExtensionCommandController.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/application/ApiServer.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/OwnershipClaim.hpp"
#include "ui/application/ScriptApi.hpp"
#include "ui/qml_types.hpp"

namespace Catch {
template <>
struct StringMaker<QString> {
    static std::string convert(const QString& value) { return "\"" + value.toStdString() + "\""; }
};
} // namespace Catch

namespace {

using namespace zinc::application;
namespace frame = zinc::application::frame;
namespace ep = zinc::application::endpoint;

void registerTypesOnce() {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
}

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        QTest::qWait(10);
    }
    return predicate();
}

struct ScopedEnv {
    void set(const char* name, const QByteArray& value) {
        saved_.push_back({name, qEnvironmentVariableIsSet(name), qgetenv(name)});
        qputenv(name, value);
    }
    ~ScopedEnv() {
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
            if (it->had) qputenv(it->name, it->value);
            else qunsetenv(it->name);
        }
    }

private:
    struct Saved {
        const char* name;
        bool had;
        QByteArray value;
    };
    std::vector<Saved> saved_;
};

struct OpenPageHandlerGuard {
    explicit OpenPageHandlerGuard(zinc::ui::LiveDocumentRegistry::OpenPageHandler handler) {
        zinc::ui::LiveDocumentRegistry::instance().setOpenPageHandler(std::move(handler));
    }
    ~OpenPageHandlerGuard() { zinc::ui::LiveDocumentRegistry::instance().setOpenPageHandler({}); }
};

struct ScriptProviderGuard {
    ~ScriptProviderGuard() { zinc::ui::ScriptApi::setContextProvider({}); }
};

QString codeOf(const ResponseEnvelope& r) { return r.ok ? QString() : codeString(r.error.code); }
QString reasonOf(const ResponseEnvelope& r) { return r.error.details.value(QStringLiteral("reason")).toString(); }

void checkConforms(const Dispatcher& dispatcher, const QString& method, const ResponseEnvelope& r) {
    INFO(method.toStdString() << " error: " << codeOf(r).toStdString() << " " << r.error.message.toStdString());
    REQUIRE(r.ok);
    const auto* op = dispatcher.registry().find(method);
    REQUIRE(op);
    const auto violation = validateAgainstSchema(r.result, op->result, QStringLiteral("result"));
    INFO(method.toStdString() << " schema violation: "
                              << (violation ? violation->path.toStdString() + ": " + violation->message.toStdString() : ""));
    CHECK_FALSE(violation.has_value());
}

// ---- Headless fixture -----------------------------------------------------------------------

struct HeadlessFixture {
    QTemporaryDir dir;
    zinc::ui::DataStore store;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    Dispatcher dispatcher;

    explicit HeadlessFixture(bool withLiveRegistry = false) {
        REQUIRE(dir.isValid());
        ScopedEnv env;
        env.set("ZINC_DB_PATH", dir.filePath(QStringLiteral("m5.db")).toUtf8());
        REQUIRE(store.initialize());
        services = std::make_unique<zinc::ui::DataStoreServices>(
            store, withLiveRegistry ? &zinc::ui::LiveDocumentRegistry::instance() : nullptr);
    }

    ExecutionContext ctx(bool unbounded = false) const { return services->context(unbounded); }

    ResponseEnvelope call(const QString& method, const QJsonObject& params = {},
                          const ExecutionContext* context = nullptr) {
        QJsonObject req{{QStringLiteral("apiVersion"), 1},
                        {QStringLiteral("id"), QStringLiteral("r1")},
                        {QStringLiteral("method"), method},
                        {QStringLiteral("params"), params}};
        const auto c = context ? *context : ctx();
        return dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), c);
    }

    QString createPageWithMarkdown(const QString& title, const QString& markdown) {
        const auto created = call(QStringLiteral("pages.create"), {{QStringLiteral("title"), title}});
        REQUIRE(created.ok);
        const auto pageId = created.result.value(QStringLiteral("pageId")).toString();
        REQUIRE(store.savePageContentMarkdown(pageId, markdown));
        return pageId;
    }

    QString createFilePage(const QString& filename, const QString& markdown) {
        const QString wsDir = dir.filePath(QStringLiteral("ws"));
        REQUIRE(QDir().mkpath(wsDir));
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(wsDir)));
        const QString srcPath = dir.filePath(filename);
        QFile f(srcPath);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write(markdown.toUtf8());
        f.close();
        const QString docId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(srcPath));
        REQUIRE_FALSE(docId.isEmpty());
        return QStringLiteral("doc:") + docId;
    }
};

// ---- Live Editor fixture --------------------------------------------------------------------

struct LiveHost {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QObject* a = nullptr;  // BlockEditor
    QObject* m = nullptr;  // MarkdownEditor
    zinc::ui::DataStore* store = nullptr;
    std::unique_ptr<zinc::ui::DataStoreServices> services;
    Dispatcher dispatcher;

    QVariant callQml(const char* fn, const QVariant& arg = {}) {
        QVariant out;
        if (arg.isValid())
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, arg));
        else
            QMetaObject::invokeMethod(root.get(), fn, Q_RETURN_ARG(QVariant, out));
        return out;
    }

    void seed(const QString& markdown) { REQUIRE(callQml("seedPage", markdown).toBool()); }
    void load(const QString& which) { callQml("load", which); }

    QObject* editor(const QString& which) const { return which == QLatin1String("m") ? m : a; }
    QObject* blockModel() const { return a->property("blocksModel").value<QObject*>(); }
    int blockCount() const { return blockModel()->property("count").toInt(); }
    bool dirty(const QString& which) const { return editor(which)->property("dirty").toBool(); }
    QString stored() const { return store->getPageContentMarkdown(QStringLiteral("p1")); }
    QString liveMarkdown() { return callQml("liveTextOf", QStringLiteral("m")).toString(); }

    int undoIdx() const {
        int out = -1;
        QMetaObject::invokeMethod(blockModel(), "undoIndex", Q_RETURN_ARG(int, out));
        return out;
    }

    QVariantMap rowAt(int row) const {
        QVariantMap map;
        QMetaObject::invokeMethod(blockModel(), "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
        return map;
    }

    QString contentAt(int row) const { return rowAt(row).value(QStringLiteral("content")).toString(); }
    QString blockTypeAt(int row) const { return rowAt(row).value(QStringLiteral("blockType")).toString(); }
    QString blockIdAt(int row) const { return rowAt(row).value(QStringLiteral("blockId")).toString(); }
    QString languageAt(int row) const { return rowAt(row).value(QStringLiteral("language")).toString(); }

    ResponseEnvelope request(const QString& method, const QJsonObject& params) {
        QJsonObject req{{QStringLiteral("apiVersion"), 1},
                        {QStringLiteral("id"), QStringLiteral("live1")},
                        {QStringLiteral("method"), method},
                        {QStringLiteral("params"), params}};
        return dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), services->context(false));
    }
};

std::unique_ptr<LiveHost> makeLiveHost() {
    registerTypesOnce();
    auto host = std::make_unique<LiveHost>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 600; height: 640; visible: true\n"
        "    property alias a: edA\n"
        "    property alias m: edM\n"
        "    function ed(which) { return which === 'm' ? edM : edA }\n"
        "    function seedPage(markdown) {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.applyPageUpdates([{ pageId: 'p1', title: 'P1', parentId: '', depth: 0,\n"
        "            sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: markdown }])\n"
        "        return true\n"
        "    }\n"
        "    function load(which) { return ed(which).loadPage('p1') }\n"
        "    function liveTextOf(which) { return ed(which).liveText() }\n"
        "    BlockEditor { id: edA; anchors.fill: parent }\n"
        "    MarkdownEditor { id: edM; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/M5LiveHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->a = host->root->property("a").value<QObject*>();
    host->m = host->root->property("m").value<QObject*>();
    qobject_cast<QQuickWindow*>(host->root.get())->show();
    host->store = zinc::ui::DataStore::create(&host->engine, nullptr);
    host->services = std::make_unique<zinc::ui::DataStoreServices>(*host->store, &zinc::ui::LiveDocumentRegistry::instance());
    return host;
}

QVariant evalIn(QObject* scope, const QString& expression) {
    QQmlExpression expr(QQmlEngine::contextForObject(scope), scope, expression);
    const QVariant value = expr.evaluate();
    INFO(expression.toStdString() << " -> " << expr.error().toString().toStdString());
    REQUIRE_FALSE(expr.hasError());
    return value;
}

} // namespace

// ===================================================================================================
// 1. Headless & Service tests ([qml][application][m5])
// ===================================================================================================

TEST_CASE("M5 headless: blocks.list returns headless handles and accurate block metadata", "[qml][application][m5]") {
    HeadlessFixture f;
    const QString md = QStringLiteral(
        "# Heading One\n\n"
        "Plain paragraph\n\n"
        "- [x] Done task\n\n"
        "- [ ] Open task\n\n"
        "```python\nprint('hi')\n```\n");
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("Blocks"), md);

    const auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.list"), listed);
    CHECK(listed.result.value(QStringLiteral("pageId")).toString() == pageId);
    const QString rev = listed.result.value(QStringLiteral("revision")).toString();
    CHECK(rev == revisionFor(pageId, md));

    const auto blocks = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(blocks.size() == 5);

    for (int i = 0; i < blocks.size(); ++i) {
        const QString hStr = blocks.at(i).toObject().value(QStringLiteral("handle")).toString();
        CHECK(hStr == QStringLiteral("bh1.h.%1.%2").arg(rev).arg(i));
        const auto decoded = decodeBlockHandle(hStr);
        REQUIRE(decoded.has_value());
        CHECK(decoded->kind == BlockHandle::Kind::Headless);
        CHECK(decoded->revision == rev);
        CHECK(decoded->ordinal == i);
    }

    CHECK(blocks.at(0).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("heading"));
    CHECK(blocks.at(0).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Heading One"));
    CHECK(blocks.at(0).toObject().value(QStringLiteral("headingLevel")).toInt() == 1);

    CHECK(blocks.at(1).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("paragraph"));
    CHECK(blocks.at(1).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Plain paragraph"));

    CHECK(blocks.at(2).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("todo"));
    CHECK(blocks.at(2).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Done task"));
    CHECK(blocks.at(2).toObject().value(QStringLiteral("checked")).toBool() == true);

    CHECK(blocks.at(3).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("todo"));
    CHECK(blocks.at(3).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Open task"));
    CHECK(blocks.at(3).toObject().value(QStringLiteral("checked")).toBool() == false);

    CHECK(blocks.at(4).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("code"));
    CHECK(blocks.at(4).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("print('hi')"));
    CHECK(blocks.at(4).toObject().value(QStringLiteral("language")).toString() == QStringLiteral("python"));

    const auto missing = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("no-such-page")}});
    CHECK(codeOf(missing) == QStringLiteral("not-found"));
}

TEST_CASE("M5 headless: blocks.update updates blocks and enforces validation, preconditions, and read-only",
          "[qml][application][m5]") {
    HeadlessFixture f;
    const QString initial = QStringLiteral("first\n\nsecond\n\n```js\nconst x = 1;\n```\n");
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("Update"), initial);

    // 1. paragraph -> paragraph
    auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    QString rev = listed.result.value(QStringLiteral("revision")).toString();
    QString h0 = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();

    const auto r1 = f.call(QStringLiteral("blocks.update"),
                           {{QStringLiteral("pageId"), pageId},
                            {QStringLiteral("handle"), h0},
                            {QStringLiteral("expectedRevision"), rev},
                            {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                  {QStringLiteral("text"), QStringLiteral("first updated")}}}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.update"), r1);
    CHECK(r1.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    CHECK(r1.result.value(QStringLiteral("type")).toString() == QStringLiteral("paragraph"));
    CHECK(f.store.getPageContentMarkdown(pageId) == QStringLiteral("first updated\n\nsecond\n\n```js\nconst x = 1;\n```\n"));
    const QString staleRev = rev;
    const QString staleHandle = h0;
    rev = r1.result.value(QStringLiteral("revision")).toString();

    // 2. paragraph -> code
    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString h1 = listed.result.value(QStringLiteral("blocks")).toArray().at(1).toObject().value(QStringLiteral("handle")).toString();
    const auto r2 = f.call(QStringLiteral("blocks.update"),
                           {{QStringLiteral("pageId"), pageId},
                            {QStringLiteral("handle"), h1},
                            {QStringLiteral("expectedRevision"), rev},
                            {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("code")},
                                                                  {QStringLiteral("text"), QStringLiteral("echo ok")},
                                                                  {QStringLiteral("language"), QStringLiteral("sh")}}}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.update"), r2);
    CHECK(r2.result.value(QStringLiteral("type")).toString() == QStringLiteral("code"));
    rev = r2.result.value(QStringLiteral("revision")).toString();

    // 3. code -> code preserving backticks and Unicode
    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString h2 = listed.result.value(QStringLiteral("blocks")).toArray().at(2).toObject().value(QStringLiteral("handle")).toString();
    const QString trickyCode = QString::fromUtf8("line 1\n```inner```\nh\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80");
    const auto r3 = f.call(QStringLiteral("blocks.update"),
                           {{QStringLiteral("pageId"), pageId},
                            {QStringLiteral("handle"), h2},
                            {QStringLiteral("expectedRevision"), rev},
                            {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("code")},
                                                                  {QStringLiteral("text"), trickyCode},
                                                                  {QStringLiteral("language"), QStringLiteral("markdown")}}}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.update"), r3);
    rev = r3.result.value(QStringLiteral("revision")).toString();

    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const auto afterBlocks = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(afterBlocks.size() == 3);
    CHECK(afterBlocks.at(1).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("code"));
    CHECK(afterBlocks.at(1).toObject().value(QStringLiteral("language")).toString() == QStringLiteral("sh"));
    CHECK(afterBlocks.at(2).toObject().value(QStringLiteral("text")).toString() == trickyCode);
    CHECK(afterBlocks.at(2).toObject().value(QStringLiteral("language")).toString() == QStringLiteral("markdown"));

    const QString curH0 = afterBlocks.at(0).toObject().value(QStringLiteral("handle")).toString();
    const QString snapshotBeforeErrors = f.store.getPageContentMarkdown(pageId);

    // 4. Reject invalid block type/fields
    CHECK(codeOf(f.call(QStringLiteral("blocks.update"),
                        {{QStringLiteral("pageId"), pageId},
                         {QStringLiteral("handle"), curH0},
                         {QStringLiteral("expectedRevision"), rev},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("table")},
                                                               {QStringLiteral("text"), QStringLiteral("nope")}}}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("blocks.update"),
                        {{QStringLiteral("pageId"), pageId},
                         {QStringLiteral("handle"), curH0},
                         {QStringLiteral("expectedRevision"), rev},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}}}}))
          == QStringLiteral("invalid-arguments"));

    // 5. Reject zinc-repl* language
    for (const QString& replLang : {QStringLiteral("zinc-repl"), QStringLiteral("zinc-repl-gambit"), QStringLiteral("zinc-repl:pkg/py")}) {
        const auto badLang = f.call(QStringLiteral("blocks.update"),
                                    {{QStringLiteral("pageId"), pageId},
                                     {QStringLiteral("handle"), curH0},
                                     {QStringLiteral("expectedRevision"), rev},
                                     {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("code")},
                                                                           {QStringLiteral("text"), QStringLiteral("(+ 1 2)")},
                                                                           {QStringLiteral("language"), replLang}}}});
        CHECK(codeOf(badLang) == QStringLiteral("invalid-arguments"));
    }

    // 6. Reject blank-line paragraph
    const auto blankLine = f.call(QStringLiteral("blocks.update"),
                                  {{QStringLiteral("pageId"), pageId},
                                   {QStringLiteral("handle"), curH0},
                                   {QStringLiteral("expectedRevision"), rev},
                                   {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                         {QStringLiteral("text"), QStringLiteral("line1\n\nline2")}}}});
    CHECK(codeOf(blankLine) == QStringLiteral("invalid-arguments"));

    // 7. Reject stale expectedRevision
    const auto staleRevRes = f.call(QStringLiteral("blocks.update"),
                                    {{QStringLiteral("pageId"), pageId},
                                     {QStringLiteral("handle"), curH0},
                                     {QStringLiteral("expectedRevision"), staleRev},
                                     {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                           {QStringLiteral("text"), QStringLiteral("x")}}}});
    CHECK(codeOf(staleRevRes) == QStringLiteral("stale-target"));
    CHECK(reasonOf(staleRevRes) == QStringLiteral("revision-changed"));

    // 8. Reject stale handle
    const auto staleHandleRes = f.call(QStringLiteral("blocks.update"),
                                       {{QStringLiteral("pageId"), pageId},
                                        {QStringLiteral("handle"), staleHandle},
                                        {QStringLiteral("expectedRevision"), rev},
                                        {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                              {QStringLiteral("text"), QStringLiteral("x")}}}});
    CHECK(codeOf(staleHandleRes) == QStringLiteral("stale-target"));
    CHECK(f.store.getPageContentMarkdown(pageId) == snapshotBeforeErrors);

    // 9. Reject built-in page (read-only)
    const auto builtInList = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")}});
    REQUIRE(builtInList.ok);
    const QString builtInRev = builtInList.result.value(QStringLiteral("revision")).toString();
    const QString builtInH0 = builtInList.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();
    const auto builtInUpd = f.call(QStringLiteral("blocks.update"),
                                   {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")},
                                    {QStringLiteral("handle"), builtInH0},
                                    {QStringLiteral("expectedRevision"), builtInRev},
                                    {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                          {QStringLiteral("text"), QStringLiteral("hack")}}}});
    CHECK(codeOf(builtInUpd) == QStringLiteral("read-only"));

    // 10. Reject file page (read-only)
    const QString filePageId = f.createFilePage(QStringLiteral("ro.md"), QStringLiteral("file para\n"));
    const auto fileList = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), filePageId}});
    REQUIRE(fileList.ok);
    const auto fileUpd = f.call(QStringLiteral("blocks.update"),
                                {{QStringLiteral("pageId"), filePageId},
                                 {QStringLiteral("handle"), fileList.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString()},
                                 {QStringLiteral("expectedRevision"), fileList.result.value(QStringLiteral("revision")).toString()},
                                 {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                       {QStringLiteral("text"), QStringLiteral("changed")}}}});
    CHECK(codeOf(fileUpd) == QStringLiteral("read-only"));
}

TEST_CASE("M5 headless: blocks.delete deletes first, middle, and last blocks and rejects stale/read-only",
          "[qml][application][m5]") {
    HeadlessFixture f;
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("Del"), QStringLiteral("A\n\nB\n\nC\n\nD\n"));

    // Delete middle ("B")
    auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString rev0 = listed.result.value(QStringLiteral("revision")).toString();
    const auto b0 = listed.result.value(QStringLiteral("blocks")).toArray();
    const QString staleH = b0.at(1).toObject().value(QStringLiteral("handle")).toString();
    const auto dMid = f.call(QStringLiteral("blocks.delete"),
                             {{QStringLiteral("pageId"), pageId},
                              {QStringLiteral("handle"), staleH},
                              {QStringLiteral("expectedRevision"), rev0}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.delete"), dMid);
    CHECK(dMid.result.value(QStringLiteral("deleted")).toBool() == true);
    CHECK(f.store.getPageContentMarkdown(pageId) == QStringLiteral("A\n\nC\n\nD\n"));

    // Delete first ("A")
    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString rev1 = listed.result.value(QStringLiteral("revision")).toString();
    const QString hFirst = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();
    const auto dFirst = f.call(QStringLiteral("blocks.delete"),
                               {{QStringLiteral("pageId"), pageId},
                                {QStringLiteral("handle"), hFirst},
                                {QStringLiteral("expectedRevision"), rev1}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.delete"), dFirst);
    CHECK(f.store.getPageContentMarkdown(pageId) == QStringLiteral("C\n\nD\n"));

    // Delete last ("D")
    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString rev2 = listed.result.value(QStringLiteral("revision")).toString();
    const QString hLast = listed.result.value(QStringLiteral("blocks")).toArray().at(1).toObject().value(QStringLiteral("handle")).toString();
    const auto dLast = f.call(QStringLiteral("blocks.delete"),
                              {{QStringLiteral("pageId"), pageId},
                               {QStringLiteral("handle"), hLast},
                               {QStringLiteral("expectedRevision"), rev2}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.delete"), dLast);
    CHECK(f.store.getPageContentMarkdown(pageId) == QStringLiteral("C\n"));

    // Stale revision and stale handle rejected
    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    const QString curRev = listed.result.value(QStringLiteral("revision")).toString();
    const QString curH = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();
    CHECK(codeOf(f.call(QStringLiteral("blocks.delete"),
                        {{QStringLiteral("pageId"), pageId}, {QStringLiteral("handle"), curH}, {QStringLiteral("expectedRevision"), rev0}}))
          == QStringLiteral("stale-target"));
    CHECK(codeOf(f.call(QStringLiteral("blocks.delete"),
                        {{QStringLiteral("pageId"), pageId}, {QStringLiteral("handle"), staleH}, {QStringLiteral("expectedRevision"), curRev}}))
          == QStringLiteral("stale-target"));

    // Read-only built-in page rejected
    const auto builtInList = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")}});
    REQUIRE(builtInList.ok);
    CHECK(codeOf(f.call(QStringLiteral("blocks.delete"),
                        {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")},
                         {QStringLiteral("handle"), builtInList.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString()},
                         {QStringLiteral("expectedRevision"), builtInList.result.value(QStringLiteral("revision")).toString()}}))
          == QStringLiteral("read-only"));
}

TEST_CASE("M5 headless: blocks.move moves blocks before and after in both directions and rejects invalid/stale",
          "[qml][application][m5]") {
    HeadlessFixture f;
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("Move"), QStringLiteral("A\n\nB\n\nC\n"));

    auto blockTexts = [&]() {
        const auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
        REQUIRE(listed.ok);
        QStringList texts;
        for (const auto& v : listed.result.value(QStringLiteral("blocks")).toArray()) {
            texts << v.toObject().value(QStringLiteral("text")).toString();
        }
        return texts;
    };

    auto moveIndices = [&](int fromIdx, const QString& position, int targetIdx) {
        const auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
        REQUIRE(listed.ok);
        const QString rev = listed.result.value(QStringLiteral("revision")).toString();
        const auto arr = listed.result.value(QStringLiteral("blocks")).toArray();
        const QString hFrom = arr.at(fromIdx).toObject().value(QStringLiteral("handle")).toString();
        const QString hTarget = arr.at(targetIdx).toObject().value(QStringLiteral("handle")).toString();
        return f.call(QStringLiteral("blocks.move"),
                      {{QStringLiteral("pageId"), pageId},
                       {QStringLiteral("handle"), hFrom},
                       {QStringLiteral("position"), position},
                       {QStringLiteral("targetHandle"), hTarget},
                       {QStringLiteral("expectedRevision"), rev}});
    };

    // Start: [A, B, C]
    // 1. index 0 -> after 2 => [B, C, A]
    auto r = moveIndices(0, QStringLiteral("after"), 2);
    checkConforms(f.dispatcher, QStringLiteral("blocks.move"), r);
    CHECK(blockTexts() == QStringList({QStringLiteral("B"), QStringLiteral("C"), QStringLiteral("A")}));

    // 2. index 2 -> before 0 => [A, B, C]
    r = moveIndices(2, QStringLiteral("before"), 0);
    checkConforms(f.dispatcher, QStringLiteral("blocks.move"), r);
    CHECK(blockTexts() == QStringList({QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}));

    // 3. index 0 -> before 2 => [B, A, C]
    r = moveIndices(0, QStringLiteral("before"), 2);
    checkConforms(f.dispatcher, QStringLiteral("blocks.move"), r);
    CHECK(blockTexts() == QStringList({QStringLiteral("B"), QStringLiteral("A"), QStringLiteral("C")}));

    // 4. index 2 -> after 0 => [B, C, A]
    r = moveIndices(2, QStringLiteral("after"), 0);
    checkConforms(f.dispatcher, QStringLiteral("blocks.move"), r);
    CHECK(blockTexts() == QStringList({QStringLiteral("B"), QStringLiteral("C"), QStringLiteral("A")}));

    // Error cases
    const auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    const QString rev = listed.result.value(QStringLiteral("revision")).toString();
    const auto arr = listed.result.value(QStringLiteral("blocks")).toArray();
    const QString h0 = arr.at(0).toObject().value(QStringLiteral("handle")).toString();
    const QString h1 = arr.at(1).toObject().value(QStringLiteral("handle")).toString();

    // handle == targetHandle
    CHECK(codeOf(f.call(QStringLiteral("blocks.move"),
                        {{QStringLiteral("pageId"), pageId},
                         {QStringLiteral("handle"), h0},
                         {QStringLiteral("position"), QStringLiteral("after")},
                         {QStringLiteral("targetHandle"), h0},
                         {QStringLiteral("expectedRevision"), rev}}))
          == QStringLiteral("invalid-arguments"));

    // stale revision
    CHECK(codeOf(f.call(QStringLiteral("blocks.move"),
                        {{QStringLiteral("pageId"), pageId},
                         {QStringLiteral("handle"), h0},
                         {QStringLiteral("position"), QStringLiteral("after")},
                         {QStringLiteral("targetHandle"), h1},
                         {QStringLiteral("expectedRevision"), QStringLiteral("r1-deadbeef")}}))
          == QStringLiteral("stale-target"));

    // stale handle
    CHECK(codeOf(f.call(QStringLiteral("blocks.move"),
                        {{QStringLiteral("pageId"), pageId},
                         {QStringLiteral("handle"), QStringLiteral("bh1.h.r1-deadbeef.0")},
                         {QStringLiteral("position"), QStringLiteral("after")},
                         {QStringLiteral("targetHandle"), h1},
                         {QStringLiteral("expectedRevision"), rev}}))
          == QStringLiteral("stale-target"));
}

TEST_CASE("M5 headless: pages.setMarkdown replaces content, enforces expectedRevision, handles empty, rejects read-only",
          "[qml][application][m5]") {
    HeadlessFixture f;
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("SetMd"), QStringLiteral("old content"));
    const QString rev0 = revisionFor(pageId, QStringLiteral("old content"));

    const auto r1 = f.call(QStringLiteral("pages.setMarkdown"),
                           {{QStringLiteral("pageId"), pageId},
                            {QStringLiteral("expectedRevision"), rev0},
                            {QStringLiteral("markdown"), QStringLiteral("# New\n\nBody\n")}});
    checkConforms(f.dispatcher, QStringLiteral("pages.setMarkdown"), r1);
    CHECK(r1.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    CHECK(f.store.getPageContentMarkdown(pageId) == QStringLiteral("# New\n\nBody\n"));
    const QString rev1 = r1.result.value(QStringLiteral("revision")).toString();
    CHECK(rev1 == revisionFor(pageId, QStringLiteral("# New\n\nBody\n")));

    // Stale expectedRevision rejected
    const auto stale = f.call(QStringLiteral("pages.setMarkdown"),
                              {{QStringLiteral("pageId"), pageId},
                               {QStringLiteral("expectedRevision"), rev0},
                               {QStringLiteral("markdown"), QStringLiteral("nope")}});
    CHECK(codeOf(stale) == QStringLiteral("stale-target"));
    CHECK(reasonOf(stale) == QStringLiteral("revision-changed"));
    CHECK(f.store.getPageContentMarkdown(pageId) == QStringLiteral("# New\n\nBody\n"));

    // Empty Markdown succeeds
    const auto empty = f.call(QStringLiteral("pages.setMarkdown"),
                              {{QStringLiteral("pageId"), pageId},
                               {QStringLiteral("expectedRevision"), rev1},
                               {QStringLiteral("markdown"), QString()}});
    checkConforms(f.dispatcher, QStringLiteral("pages.setMarkdown"), empty);
    CHECK(f.store.getPageContentMarkdown(pageId).isEmpty());

    // Built-in page rejected
    const auto builtInGet = f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")}});
    REQUIRE(builtInGet.ok);
    const QString builtInRev = builtInGet.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();
    CHECK(codeOf(f.call(QStringLiteral("pages.setMarkdown"),
                        {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")},
                         {QStringLiteral("expectedRevision"), builtInRev},
                         {QStringLiteral("markdown"), QStringLiteral("x")}}))
          == QStringLiteral("read-only"));

    // File page rejected
    const QString filePageId = f.createFilePage(QStringLiteral("setmd.md"), QStringLiteral("orig\n"));
    const auto fileGet = f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), filePageId}});
    REQUIRE(fileGet.ok);
    const QString fileRev = fileGet.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();
    CHECK(codeOf(f.call(QStringLiteral("pages.setMarkdown"),
                        {{QStringLiteral("pageId"), filePageId},
                         {QStringLiteral("expectedRevision"), fileRev},
                         {QStringLiteral("markdown"), QStringLiteral("x")}}))
          == QStringLiteral("read-only"));
}

TEST_CASE("M5 headless: notebooks.rename and pages.rename trim whitespace and validate errors",
          "[qml][application][m5]") {
    HeadlessFixture f;
    const QString nbId = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("Old NB")}})
                             .result.value(QStringLiteral("notebookId"))
                             .toString();
    const QString pageId = f.call(QStringLiteral("pages.create"),
                                  {{QStringLiteral("title"), QStringLiteral("Old Page")}, {QStringLiteral("notebookId"), nbId}})
                               .result.value(QStringLiteral("pageId"))
                               .toString();

    // notebooks.rename trims whitespace
    const auto nbRen = f.call(QStringLiteral("notebooks.rename"),
                              {{QStringLiteral("notebookId"), nbId}, {QStringLiteral("name"), QStringLiteral("  New NB  ")}});
    checkConforms(f.dispatcher, QStringLiteral("notebooks.rename"), nbRen);
    CHECK(nbRen.result.value(QStringLiteral("name")).toString() == QStringLiteral("New NB"));
    CHECK(f.store.getNotebook(nbId).value(QStringLiteral("name")).toString() == QStringLiteral("New NB"));

    // notebooks.rename errors
    CHECK(codeOf(f.call(QStringLiteral("notebooks.rename"), {{QStringLiteral("notebookId"), nbId}, {QStringLiteral("name"), QStringLiteral("   ")}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("notebooks.rename"), {{QStringLiteral("notebookId"), nbId}, {QStringLiteral("name"), QString()}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("notebooks.rename"), {{QStringLiteral("notebookId"), QStringLiteral("no-nb")}, {QStringLiteral("name"), QStringLiteral("X")}}))
          == QStringLiteral("not-found"));

    // pages.rename trims whitespace
    const auto pgRen = f.call(QStringLiteral("pages.rename"),
                              {{QStringLiteral("pageId"), pageId}, {QStringLiteral("title"), QStringLiteral("\tNew Page\n")}});
    checkConforms(f.dispatcher, QStringLiteral("pages.rename"), pgRen);
    CHECK(pgRen.result.value(QStringLiteral("title")).toString() == QStringLiteral("New Page"));
    CHECK(f.store.getPage(pageId).value(QStringLiteral("title")).toString() == QStringLiteral("New Page"));

    // pages.rename errors
    CHECK(codeOf(f.call(QStringLiteral("pages.rename"), {{QStringLiteral("pageId"), pageId}, {QStringLiteral("title"), QStringLiteral("   ")}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.rename"), {{QStringLiteral("pageId"), pageId}, {QStringLiteral("title"), QString()}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.rename"), {{QStringLiteral("pageId"), QStringLiteral("no-page")}, {QStringLiteral("title"), QStringLiteral("X")}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.rename"), {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")}, {QStringLiteral("title"), QStringLiteral("X")}}))
          == QStringLiteral("read-only"));

    const QString filePageId = f.createFilePage(QStringLiteral("ren.md"), QStringLiteral("hello\n"));
    CHECK(codeOf(f.call(QStringLiteral("pages.rename"), {{QStringLiteral("pageId"), filePageId}, {QStringLiteral("title"), QStringLiteral("X")}}))
          == QStringLiteral("read-only"));
}

TEST_CASE("M5 headless & live hook: pages.open requires UI in headless mode and invokes handler in live mode",
          "[qml][application][m5]") {
    SECTION("headless mode returns ui-required") {
        HeadlessFixture f(false);
        const QString pageId = f.createPageWithMarkdown(QStringLiteral("OpenMe"), QStringLiteral("hi"));
        // Grant ui.navigate so we specifically test the ui-required check rather than permission-denied.
        auto ctx = f.ctx();
        ctx.capabilities.insert(capability::kUiNavigate);
        const auto r = f.call(QStringLiteral("pages.open"), {{QStringLiteral("pageId"), pageId}}, &ctx);
        CHECK(codeOf(r) == QStringLiteral("ui-required"));
    }

    SECTION("live mode invokes OpenPageHandler and checks existence") {
        HeadlessFixture f(true);
        const QString pageId = f.createPageWithMarkdown(QStringLiteral("OpenLive"), QStringLiteral("hi"));

        QList<std::pair<QString, bool>> calls;
        OpenPageHandlerGuard guard([&](const QString& id, bool newTab) -> ApiResult<bool> {
            calls.append({id, newTab});
            return ApiResult<bool>::ok(true);
        });

        // Missing page -> not-found, handler never called
        const auto missing = f.call(QStringLiteral("pages.open"), {{QStringLiteral("pageId"), QStringLiteral("ghost")}});
        CHECK(codeOf(missing) == QStringLiteral("not-found"));
        CHECK(calls.isEmpty());

        // Default newTab=false
        const auto r1 = f.call(QStringLiteral("pages.open"), {{QStringLiteral("pageId"), pageId}});
        checkConforms(f.dispatcher, QStringLiteral("pages.open"), r1);
        CHECK(r1.result.value(QStringLiteral("pageId")).toString() == pageId);
        CHECK(r1.result.value(QStringLiteral("opened")).toBool() == true);
        REQUIRE(calls.size() == 1);
        CHECK(calls.at(0).first == pageId);
        CHECK(calls.at(0).second == false);

        // Explicit newTab=true
        const auto r2 = f.call(QStringLiteral("pages.open"), {{QStringLiteral("pageId"), pageId}, {QStringLiteral("newTab"), true}});
        checkConforms(f.dispatcher, QStringLiteral("pages.open"), r2);
        REQUIRE(calls.size() == 2);
        CHECK(calls.at(1).first == pageId);
        CHECK(calls.at(1).second == true);
    }
}

// ===================================================================================================
// 2. Live BlockEditor & MarkdownEditor tests ([qml][live-document][m5])
// ===================================================================================================

TEST_CASE("M5 live BlockEditor: list, update, move, delete, and setMarkdown with single-step undo/redo and flush",
          "[qml][live-document][m5]") {
    auto h = makeLiveHost();
    h->seed(QStringLiteral("Alpha\n\nBeta\n\nGamma\n"));
    h->load(QStringLiteral("a"));
    REQUIRE(waitUntil([&] { return h->blockCount() == 3; }));

    // 1. blocks.list returns live Kind::Block handles
    auto listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.list"), listed);
    auto arr = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(arr.size() == 3);
    for (int i = 0; i < 3; ++i) {
        const auto decoded = decodeBlockHandle(arr.at(i).toObject().value(QStringLiteral("handle")).toString());
        REQUIRE(decoded.has_value());
        CHECK(decoded->kind == BlockHandle::Kind::Block);
        CHECK(decoded->blockId == h->blockIdAt(i));
    }

    // 2. blocks.update: in-place, one undo step, redo restores, flush persists, focus unchanged
    const bool focusBefore = h->a->property("activeFocus").toBool();
    const int undoBeforeUpdate = h->undoIdx();
    const QString rev0 = listed.result.value(QStringLiteral("revision")).toString();
    const QString h1 = arr.at(1).toObject().value(QStringLiteral("handle")).toString();
    const QString id1Before = h->blockIdAt(1);

    const auto upd = h->request(QStringLiteral("blocks.update"),
                                {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                 {QStringLiteral("handle"), h1},
                                 {QStringLiteral("expectedRevision"), rev0},
                                 {QStringLiteral("flush"), true},
                                 {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("code")},
                                                                       {QStringLiteral("text"), QStringLiteral("beta_code()")},
                                                                       {QStringLiteral("language"), QStringLiteral("python")}}}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.update"), upd);
    CHECK(upd.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    CHECK(h->blockIdAt(1) == id1Before);
    CHECK(h->blockTypeAt(1) == QStringLiteral("code"));
    CHECK(h->contentAt(1) == QStringLiteral("beta_code()"));
    CHECK(h->languageAt(1) == QStringLiteral("python"));
    CHECK(h->undoIdx() == undoBeforeUpdate + 1);
    CHECK(h->a->property("activeFocus").toBool() == focusBefore);
    CHECK_FALSE(h->dirty(QStringLiteral("a")));
    CHECK(h->stored().contains(QStringLiteral("```python\nbeta_code()\n```")));

    QMetaObject::invokeMethod(h->blockModel(), "undo");
    CHECK(h->blockTypeAt(1) == QStringLiteral("paragraph"));
    CHECK(h->contentAt(1) == QStringLiteral("Beta"));
    QMetaObject::invokeMethod(h->blockModel(), "redo");
    CHECK(h->blockTypeAt(1) == QStringLiteral("code"));
    CHECK(h->contentAt(1) == QStringLiteral("beta_code()"));

    // 3. blocks.move: both directions, preserves block identity, remaps row state, one undo step, redo restores
    h->a->setProperty("currentBlockIndex", 0);
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    arr = listed.result.value(QStringLiteral("blocks")).toArray();
    const QString revBeforeMove1 = listed.result.value(QStringLiteral("revision")).toString();
    const QString id0 = h->blockIdAt(0);
    const int undoBeforeMove1 = h->undoIdx();

    const auto mvAfter = h->request(QStringLiteral("blocks.move"),
                                    {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                     {QStringLiteral("handle"), arr.at(0).toObject().value(QStringLiteral("handle")).toString()},
                                     {QStringLiteral("position"), QStringLiteral("after")},
                                     {QStringLiteral("targetHandle"), arr.at(2).toObject().value(QStringLiteral("handle")).toString()},
                                     {QStringLiteral("expectedRevision"), revBeforeMove1}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.move"), mvAfter);
    CHECK(h->contentAt(0) == QStringLiteral("beta_code()"));
    CHECK(h->contentAt(1) == QStringLiteral("Gamma"));
    CHECK(h->contentAt(2) == QStringLiteral("Alpha"));
    CHECK(h->blockIdAt(2) == id0);  // identity preserved
    CHECK(h->a->property("currentBlockIndex").toInt() == 2);  // row state remapped
    CHECK(h->undoIdx() == undoBeforeMove1 + 1);

    QMetaObject::invokeMethod(h->blockModel(), "undo");
    CHECK(h->contentAt(0) == QStringLiteral("Alpha"));
    QMetaObject::invokeMethod(h->blockModel(), "redo");
    CHECK(h->contentAt(2) == QStringLiteral("Alpha"));

    // Move back: index 2 ("Alpha") before index 0 ("beta_code()")
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    arr = listed.result.value(QStringLiteral("blocks")).toArray();
    const int undoBeforeMove2 = h->undoIdx();
    const auto mvBefore = h->request(QStringLiteral("blocks.move"),
                                     {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                      {QStringLiteral("handle"), arr.at(2).toObject().value(QStringLiteral("handle")).toString()},
                                      {QStringLiteral("position"), QStringLiteral("before")},
                                      {QStringLiteral("targetHandle"), arr.at(0).toObject().value(QStringLiteral("handle")).toString()},
                                      {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.move"), mvBefore);
    CHECK(h->contentAt(0) == QStringLiteral("Alpha"));
    CHECK(h->blockIdAt(0) == id0);
    CHECK(h->undoIdx() == undoBeforeMove2 + 1);

    // 4. blocks.delete: removes block, remaps row state, one undo step, redo restores
    h->a->setProperty("currentBlockIndex", 2);  // "Gamma"
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    arr = listed.result.value(QStringLiteral("blocks")).toArray();
    const int undoBeforeDel = h->undoIdx();
    const auto del = h->request(QStringLiteral("blocks.delete"),
                                {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                 {QStringLiteral("handle"), arr.at(1).toObject().value(QStringLiteral("handle")).toString()},
                                 {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.delete"), del);
    REQUIRE(h->blockCount() == 2);
    CHECK(h->contentAt(0) == QStringLiteral("Alpha"));
    CHECK(h->contentAt(1) == QStringLiteral("Gamma"));
    CHECK(h->a->property("currentBlockIndex").toInt() == 1);  // shifted down cleanly
    CHECK(h->undoIdx() == undoBeforeDel + 1);

    QMetaObject::invokeMethod(h->blockModel(), "undo");
    REQUIRE(h->blockCount() == 3);
    CHECK(h->contentAt(1) == QStringLiteral("beta_code()"));
    QMetaObject::invokeMethod(h->blockModel(), "redo");
    REQUIRE(h->blockCount() == 2);

    // 5. pages.setMarkdown: replaces blocks in one undo step, redo restores, flush persists
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    const int undoBeforeSet = h->undoIdx();
    const auto setMd = h->request(QStringLiteral("pages.setMarkdown"),
                                  {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                   {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()},
                                   {QStringLiteral("markdown"), QStringLiteral("# Replaced\n\nFresh body\n")},
                                   {QStringLiteral("flush"), true}});
    checkConforms(h->dispatcher, QStringLiteral("pages.setMarkdown"), setMd);
    CHECK(setMd.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    REQUIRE(h->blockCount() == 2);
    CHECK(h->blockTypeAt(0) == QStringLiteral("heading"));
    CHECK(h->contentAt(0) == QStringLiteral("Replaced"));
    CHECK(h->contentAt(1) == QStringLiteral("Fresh body"));
    CHECK(h->undoIdx() == undoBeforeSet + 1);
    CHECK_FALSE(h->dirty(QStringLiteral("a")));
    CHECK(h->stored().contains(QStringLiteral("# Replaced")));

    QMetaObject::invokeMethod(h->blockModel(), "undo");
    REQUIRE(h->blockCount() == 2);
    CHECK(h->contentAt(0) == QStringLiteral("Alpha"));
    CHECK(h->contentAt(1) == QStringLiteral("Gamma"));
    QMetaObject::invokeMethod(h->blockModel(), "redo");
    REQUIRE(h->blockCount() == 2);
    CHECK(h->contentAt(0) == QStringLiteral("Replaced"));
}

TEST_CASE("M5 live MarkdownEditor: list, update, delete, move, and setMarkdown as single-step QTextCursor edits",
          "[qml][live-document][m5]") {
    auto h = makeLiveHost();
    const QString initial = QStringLiteral("# Title\n\nFirst para\n\nSecond para\n\nThird para\n");
    h->seed(initial);
    h->load(QStringLiteral("m"));
    REQUIRE(h->liveMarkdown() == initial);

    auto* area = h->m->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(area);
    const bool focusBefore = area->property("activeFocus").toBool();

    // 1. blocks.list returns Kind::Text handles
    auto listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.list"), listed);
    auto arr = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(arr.size() == 4);
    for (int i = 0; i < 4; ++i) {
        const auto decoded = decodeBlockHandle(arr.at(i).toObject().value(QStringLiteral("handle")).toString());
        REQUIRE(decoded.has_value());
        CHECK(decoded->kind == BlockHandle::Kind::Text);
        CHECK(decoded->ordinal == i);
    }

    // 2. blocks.update: one undo step, preserves surrounding content, no focus stolen
    const auto upd = h->request(QStringLiteral("blocks.update"),
                                {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                 {QStringLiteral("handle"), arr.at(1).toObject().value(QStringLiteral("handle")).toString()},
                                 {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()},
                                 {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                       {QStringLiteral("text"), QStringLiteral("First UPDATED")}}}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.update"), upd);
    const QString afterUpdate = QStringLiteral("# Title\n\nFirst UPDATED\n\nSecond para\n\nThird para\n");
    CHECK(h->liveMarkdown() == afterUpdate);
    CHECK(area->property("activeFocus").toBool() == focusBefore);
    QMetaObject::invokeMethod(area, "undo");
    CHECK(h->liveMarkdown() == initial);
    QMetaObject::invokeMethod(area, "redo");
    CHECK(h->liveMarkdown() == afterUpdate);

    // 3. blocks.move: move "Third para" before "First UPDATED"
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    arr = listed.result.value(QStringLiteral("blocks")).toArray();
    const auto mv = h->request(QStringLiteral("blocks.move"),
                               {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                {QStringLiteral("handle"), arr.at(3).toObject().value(QStringLiteral("handle")).toString()},
                                {QStringLiteral("position"), QStringLiteral("before")},
                                {QStringLiteral("targetHandle"), arr.at(1).toObject().value(QStringLiteral("handle")).toString()},
                                {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.move"), mv);
    const QString afterMove = h->liveMarkdown();
    CHECK(afterMove.startsWith(QStringLiteral("# Title\n\nThird para\n\nFirst UPDATED\n\nSecond para")));
    CHECK(area->property("activeFocus").toBool() == focusBefore);
    QMetaObject::invokeMethod(area, "undo");
    CHECK(h->liveMarkdown() == afterUpdate);
    QMetaObject::invokeMethod(area, "redo");
    CHECK(h->liveMarkdown() == afterMove);

    // 4. blocks.delete: delete "First UPDATED" (now ordinal 2)
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    arr = listed.result.value(QStringLiteral("blocks")).toArray();
    const auto del = h->request(QStringLiteral("blocks.delete"),
                                {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                 {QStringLiteral("handle"), arr.at(2).toObject().value(QStringLiteral("handle")).toString()},
                                 {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()}});
    checkConforms(h->dispatcher, QStringLiteral("blocks.delete"), del);
    const QString afterDel = h->liveMarkdown();
    CHECK_FALSE(afterDel.contains(QStringLiteral("First UPDATED")));
    CHECK(afterDel.contains(QStringLiteral("# Title")));
    CHECK(afterDel.contains(QStringLiteral("Third para")));
    CHECK(afterDel.contains(QStringLiteral("Second para")));
    CHECK(area->property("activeFocus").toBool() == focusBefore);
    QMetaObject::invokeMethod(area, "undo");
    CHECK(h->liveMarkdown() == afterMove);
    QMetaObject::invokeMethod(area, "redo");
    CHECK(h->liveMarkdown() == afterDel);

    // 5. pages.setMarkdown: one undo step, no focus stolen
    listed = h->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    const QString replaced = QStringLiteral("# Brand New\n\nClean slate\n");
    const auto setMd = h->request(QStringLiteral("pages.setMarkdown"),
                                  {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                   {QStringLiteral("expectedRevision"), listed.result.value(QStringLiteral("revision")).toString()},
                                   {QStringLiteral("markdown"), replaced}});
    checkConforms(h->dispatcher, QStringLiteral("pages.setMarkdown"), setMd);
    CHECK(h->liveMarkdown() == replaced);
    CHECK(area->property("activeFocus").toBool() == focusBefore);
    QMetaObject::invokeMethod(area, "undo");
    CHECK(h->liveMarkdown() == afterDel);
    QMetaObject::invokeMethod(area, "redo");
    CHECK(h->liveMarkdown() == replaced);
}

// ===================================================================================================
// 3. IPC tests ([api-ipc][m5])
// ===================================================================================================

namespace {

struct IpcClient {
    QLocalSocket socket;
    frame::Decoder decoder;
    std::vector<QJsonObject> replies;

    explicit IpcClient(const QString& path) {
        QObject::connect(&socket, &QLocalSocket::readyRead, &socket, [this] {
            decoder.append(socket.readAll());
            for (;;) {
                auto next = decoder.next();
                if (next.state == frame::Decoder::Next::State::NeedMore || next.state == frame::Decoder::Next::State::Error) break;
                replies.push_back(QJsonDocument::fromJson(next.payload).object());
            }
        });
        socket.connectToServer(path);
        REQUIRE(socket.waitForConnected(2000));
    }

    QJsonObject call(const QString& method, const QJsonObject& params = {}) {
        const size_t before = replies.size();
        const QByteArray payload =
            QJsonDocument(QJsonObject{{QStringLiteral("apiVersion"), 1},
                                      {QStringLiteral("id"), QStringLiteral("ipc-%1").arg(before)},
                                      {QStringLiteral("method"), method},
                                      {QStringLiteral("params"), params}})
                .toJson(QJsonDocument::Compact);
        socket.write(*frame::encode(payload));
        socket.flush();
        REQUIRE(waitUntil([&] { return replies.size() > before; }, 3000));
        return replies.back();
    }
};

} // namespace

TEST_CASE("M5 IPC: Slice 1 operations work end-to-end over the local socket server", "[api-ipc][m5]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    ScopedEnv env;
    env.set("ZINC_DB_PATH", dir.filePath(QStringLiteral("ipc_m5.db")).toUtf8());
    env.set("ZINC_API_RUNTIME_DIR", dir.filePath(QStringLiteral("runtime")).toUtf8());

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    zinc::ui::DataStoreServices services(store, &zinc::ui::LiveDocumentRegistry::instance());
    QString err;
    REQUIRE(ep::preparePrivateDirectory(ep::runtimeDirectory(), &err));
    const auto paths = ep::pathsFor(ep::runtimeDirectory(), ep::scopeKey(ep::currentScopeInputs()));
    auto claim = zinc::ui::OwnershipClaim::acquire(paths.claimLock, 1000);
    REQUIRE(claim);

    zinc::ui::ApiServerHooks hooks;
    hooks.context = [&] { return services.context(false); };
    hooks.workspaceToken = [] { return QStringLiteral("t-m5"); };
    zinc::ui::ApiServer server(hooks);
    REQUIRE(server.listen(paths.socket) == zinc::ui::ApiServer::ListenResult::Listening);

    QString openedPage;
    bool openedNewTab = false;
    OpenPageHandlerGuard guard([&](const QString& pageId, bool newTab) -> ApiResult<bool> {
        openedPage = pageId;
        openedNewTab = newTab;
        return ApiResult<bool>::ok(true);
    });

    IpcClient client(paths.socket);

    const auto nb = client.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("NB1")}});
    REQUIRE(nb.value(QStringLiteral("ok")).toBool());
    const QString nbId = nb.value(QStringLiteral("result")).toObject().value(QStringLiteral("notebookId")).toString();

    const auto nbRen = client.call(QStringLiteral("notebooks.rename"),
                                   {{QStringLiteral("notebookId"), nbId}, {QStringLiteral("name"), QStringLiteral("NB1 Renamed")}});
    REQUIRE(nbRen.value(QStringLiteral("ok")).toBool());
    CHECK(nbRen.value(QStringLiteral("result")).toObject().value(QStringLiteral("name")).toString() == QStringLiteral("NB1 Renamed"));

    const auto pg = client.call(QStringLiteral("pages.create"),
                                {{QStringLiteral("title"), QStringLiteral("P1")}, {QStringLiteral("notebookId"), nbId}});
    REQUIRE(pg.value(QStringLiteral("ok")).toBool());
    const QString pageId = pg.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();

    const auto pgRen = client.call(QStringLiteral("pages.rename"),
                                   {{QStringLiteral("pageId"), pageId}, {QStringLiteral("title"), QStringLiteral("P1 Renamed")}});
    REQUIRE(pgRen.value(QStringLiteral("ok")).toBool());
    CHECK(pgRen.value(QStringLiteral("result")).toObject().value(QStringLiteral("title")).toString() == QStringLiteral("P1 Renamed"));

    const auto got = client.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), pageId}});
    const QString rev0 = got.value(QStringLiteral("result")).toObject().value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();

    const auto setMd = client.call(QStringLiteral("pages.setMarkdown"),
                                   {{QStringLiteral("pageId"), pageId},
                                    {QStringLiteral("expectedRevision"), rev0},
                                    {QStringLiteral("markdown"), QStringLiteral("One\n\nTwo\n")}});
    REQUIRE(setMd.value(QStringLiteral("ok")).toBool());

    const auto listed = client.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.value(QStringLiteral("ok")).toBool());
    const auto listRes = listed.value(QStringLiteral("result")).toObject();
    const auto blocks = listRes.value(QStringLiteral("blocks")).toArray();
    REQUIRE(blocks.size() == 2);

    const auto upd = client.call(QStringLiteral("blocks.update"),
                                 {{QStringLiteral("pageId"), pageId},
                                  {QStringLiteral("handle"), blocks.at(0).toObject().value(QStringLiteral("handle")).toString()},
                                  {QStringLiteral("expectedRevision"), listRes.value(QStringLiteral("revision")).toString()},
                                  {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")},
                                                                        {QStringLiteral("text"), QStringLiteral("One IPC")}}}});
    REQUIRE(upd.value(QStringLiteral("ok")).toBool());
    CHECK(store.getPageContentMarkdown(pageId) == QStringLiteral("One IPC\n\nTwo\n"));

    const auto opened = client.call(QStringLiteral("pages.open"), {{QStringLiteral("pageId"), pageId}, {QStringLiteral("newTab"), true}});
    REQUIRE(opened.value(QStringLiteral("ok")).toBool());
    CHECK(openedPage == pageId);
    CHECK(openedNewTab == true);
}

// ===================================================================================================
// 4. Scheme (zinc-call) & Extension Command tests ([qml][script-api][m5])
// ===================================================================================================

#if defined(ZINC_EXTENSION_HOST_PATH)

TEST_CASE("M5 Scheme REPL: Biwa cell lists blocks and updates a sibling paragraph with single-step undo",
          "[qml][script-api][m5][biwa]") {
    ScopedEnv env;
    env.set("ZINC_EXTENSION_HOST", ZINC_EXTENSION_HOST_PATH);
    ScriptProviderGuard providerGuard;

    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 700; height: 700; visible: true\n"
        "    property alias editor: ed\n"
        "    function seed(md) {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.applyPageUpdates([{ pageId: 'p1', title: 'Biwa M5', parentId: '', depth: 0,\n"
        "            sortOrder: 0, updatedAt: '2026-01-01 00:00:00', contentMarkdown: md }])\n"
        "        return true\n"
        "    }\n"
        "    BlockEditor { id: ed; cursorTabId: 'tab-m5'; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/M5BiwaReplHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* editor = root->property("editor").value<QObject*>();
    auto* store = zinc::ui::DataStore::create(&engine, nullptr);
    auto services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
    zinc::ui::ScriptApi::setContextProvider([&services] { return services->context(false); });
    qobject_cast<QQuickWindow*>(root.get())->show();

    const QString scheme = QStringLiteral(
        "(define ctx (zinc-context))\n"
        "(define pid (cdr (assoc \"pageId\" ctx)))\n"
        "(define listed (zinc-call \"blocks.list\" (list (cons \"pageId\" pid))))\n"
        "(define rev (cdr (assoc \"revision\" listed)))\n"
        "(define blocks (cdr (assoc \"blocks\" listed)))\n"
        "(define first-block (vector-ref blocks 0))\n"
        "(define handle (cdr (assoc \"handle\" first-block)))\n"
        "(define res (zinc-call \"blocks.update\"\n"
        "  (list (cons \"pageId\" pid)\n"
        "        (cons \"handle\" handle)\n"
        "        (cons \"expectedRevision\" rev)\n"
        "        (cons \"block\" (list (cons \"type\" \"paragraph\")\n"
        "                            (cons \"text\" \"updated by biwa repl\"))))))\n"
        "(cdr (assoc \"durability\" res))");

    const QString md = QStringLiteral("sibling paragraph\n\n```zinc-repl\n") + scheme + QStringLiteral("\n```\n\ntail");
    QMetaObject::invokeMethod(root.get(), "seed", Q_ARG(QVariant, md));
    QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("p1")));
    auto* model = editor->property("blocksModel").value<QObject*>();
    REQUIRE(waitUntil([&] { return model->property("count").toInt() == 3; }, 5000));

    auto* controller = editor->property("replController").value<QObject*>();
    const QString cellId = evalIn(editor, QStringLiteral("blocksModel.get(1).blockId")).toString();
    QMetaObject::invokeMethod(controller, "release", Q_ARG(QString, cellId));

    int undoBefore = -1;
    QMetaObject::invokeMethod(model, "undoIndex", Q_RETURN_ARG(int, undoBefore));

    auto* cellControl = evalIn(editor, QStringLiteral("blockItemAt(1).blockControl")).value<QObject*>();
    REQUIRE(cellControl);
    REQUIRE(QMetaObject::invokeMethod(cellControl, "runInput"));

    auto isRunning = [&]() {
        bool running = false;
        QMetaObject::invokeMethod(controller, "isRunning", Q_RETURN_ARG(bool, running), Q_ARG(QString, cellId));
        return running;
    };
    REQUIRE(waitUntil([&] { return !isRunning(); }, 15000));

    QVariantList transcript;
    QMetaObject::invokeMethod(controller, "transcript", Q_RETURN_ARG(QVariantList, transcript), Q_ARG(QString, cellId));
    QString lastError, lastValue;
    for (const auto& entry : transcript) {
        const auto m = entry.toMap();
        if (m.value(QStringLiteral("kind")).toString() == QLatin1String("error")) lastError = m.value(QStringLiteral("text")).toString();
        if (m.value(QStringLiteral("kind")).toString() == QLatin1String("value")) lastValue = m.value(QStringLiteral("text")).toString();
    }
    INFO("error: " << lastError.toStdString());
    CHECK(lastError.isEmpty());
    CHECK(lastValue == QStringLiteral("\"accepted\""));

    auto contentAt = [&](int row) {
        QVariantMap map;
        QMetaObject::invokeMethod(model, "get", Q_RETURN_ARG(QVariantMap, map), Q_ARG(int, row));
        return map.value(QStringLiteral("content")).toString();
    };
    CHECK(contentAt(0) == QStringLiteral("updated by biwa repl"));
    CHECK(contentAt(2) == QStringLiteral("tail"));

    int undoAfter = -1;
    QMetaObject::invokeMethod(model, "undoIndex", Q_RETURN_ARG(int, undoAfter));
    CHECK(undoAfter == undoBefore + 1);
    QMetaObject::invokeMethod(model, "undo");
    CHECK(contentAt(0) == QStringLiteral("sibling paragraph"));
    QMetaObject::invokeMethod(model, "redo");
    CHECK(contentAt(0) == QStringLiteral("updated by biwa repl"));

    QMetaObject::invokeMethod(controller, "releaseAll");
}

TEST_CASE("M5 Extension command: ui.navigate capability gates pages.open via zinc-call",
          "[qml][script-api][extension-commands][m5]") {
    ScopedEnv env;
    env.set("ZINC_EXTENSION_HOST", ZINC_EXTENSION_HOST_PATH);
    ScriptProviderGuard providerGuard;

    QTemporaryDir pkgRoot;
    REQUIRE(pkgRoot.isValid());
    const QDir dir(pkgRoot.path());
    REQUIRE(dir.mkpath(QStringLiteral("nav-pkg")));
    {
        QFile mf(dir.filePath(QStringLiteral("nav-pkg/manifest.json")));
        REQUIRE(mf.open(QIODevice::WriteOnly));
        mf.write(R"({
            "id": "org.example.m5-nav",
            "version": "1.0.0",
            "apiVersion": 1,
            "name": "M5 Nav",
            "entry": "main.scm",
            "commands": [
                {"id": "open-allowed", "title": "Open Allowed", "capabilities": ["ui.navigate"]},
                {"id": "open-denied", "title": "Open Denied", "capabilities": ["workspace.read"]}
            ]
        })");
    }
    {
        QFile sc(dir.filePath(QStringLiteral("nav-pkg/main.scm")));
        REQUIRE(sc.open(QIODevice::WriteOnly));
        sc.write(
            "(define-command \"open-allowed\" (lambda ()\n"
            "  (let ((res (zinc-call \"pages.open\" '((\"pageId\" . \"p2\") (\"newTab\" . #t)))))\n"
            "    (message (string-append \"opened:\" (cdr (assoc \"pageId\" res)))))))\n"
            "(define-command \"open-denied\" (lambda ()\n"
            "  (let ((code (with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
            "                (lambda () (zinc-call \"pages.open\" '((\"pageId\" . \"p2\")))))))\n"
            "    (message (string-append \"denied:\" code)))))\n");
    }

    zinc::ui::ExtensionRegistry registry(pkgRoot.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    registerTypesOnce();
    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("testRegistry"), &registry);
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 700; height: 700; visible: true\n"
        "    property alias editor: ed\n"
        "    BlockEditor { id: ed; anchors.fill: parent; extensionRegistry: testRegistry }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/M5NavCmdHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* editor = host->property("editor").value<QObject*>();
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->resetDatabase());
    store->applyPageUpdates({
        QVariantMap{{QStringLiteral("pageId"), QStringLiteral("p1")},
                    {QStringLiteral("title"), QStringLiteral("Page 1")},
                    {QStringLiteral("parentId"), QString()},
                    {QStringLiteral("depth"), 0},
                    {QStringLiteral("sortOrder"), 0},
                    {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:00")},
                    {QStringLiteral("contentMarkdown"), QStringLiteral("hello")}},
        QVariantMap{{QStringLiteral("pageId"), QStringLiteral("p2")},
                    {QStringLiteral("title"), QStringLiteral("Page 2")},
                    {QStringLiteral("parentId"), QString()},
                    {QStringLiteral("depth"), 0},
                    {QStringLiteral("sortOrder"), 1},
                    {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:00")},
                    {QStringLiteral("contentMarkdown"), QStringLiteral("target")}},
    });
    auto services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
    zinc::ui::ScriptApi::setContextProvider([&services] { return services->context(false); });
    qobject_cast<QQuickWindow*>(host.get())->show();

    QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("p1")));
    auto* model = editor->property("blocksModel").value<QObject*>();
    REQUIRE(waitUntil([&] { return model->property("count").toInt() == 1; }, 5000));

    auto* controller = host->findChild<zinc::ui::ExtensionCommandController*>();
    auto* notice = host->findChild<QObject*>(QStringLiteral("extensionCommandNotice"));
    REQUIRE(controller);
    REQUIRE(notice);

    QList<std::pair<QString, bool>> opened;
    OpenPageHandlerGuard openGuard([&](const QString& pageId, bool newTab) -> ApiResult<bool> {
        opened.append({pageId, newTab});
        return ApiResult<bool>::ok(true);
    });

    const QString blockId = evalIn(editor, QStringLiteral("blocksModel.get(0).blockId")).toString();
    const QVariantMap target{{QStringLiteral("pageId"), QStringLiteral("p1")},
                             {QStringLiteral("anchorId"), blockId},
                             {QStringLiteral("text"), QStringLiteral("hello")},
                             {QStringLiteral("start"), 0},
                             {QStringLiteral("end"), 5},
                             {QStringLiteral("editable"), true},
                             {QStringLiteral("generation"), 1}};

    // 1. Command declaring ["ui.navigate"] triggers handler
    QVariant started;
    REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, started),
                                      Q_ARG(QVariant, QStringLiteral("org.example.m5-nav")),
                                      Q_ARG(QVariant, QStringLiteral("open-allowed")),
                                      Q_ARG(QVariant, target)));
    REQUIRE(started.toBool());
    REQUIRE(waitUntil([&] { return !controller->property("busy").toBool(); }, 15000));
    INFO("notice: " << notice->property("kind").toString().toStdString()
                    << " | " << notice->property("message").toString().toStdString());
    CHECK(notice->property("kind").toString() == QStringLiteral("message"));
    CHECK(notice->property("message").toString() == QStringLiteral("opened:p2"));
    REQUIRE(opened.size() == 1);
    CHECK(opened.at(0).first == QStringLiteral("p2"));
    CHECK(opened.at(0).second == true);

    // 2. Command without ui.navigate gets permission-denied and does not trigger handler
    REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, started),
                                      Q_ARG(QVariant, QStringLiteral("org.example.m5-nav")),
                                      Q_ARG(QVariant, QStringLiteral("open-denied")),
                                      Q_ARG(QVariant, target)));
    REQUIRE(started.toBool());
    REQUIRE(waitUntil([&] { return !controller->property("busy").toBool(); }, 15000));
    INFO("notice: " << notice->property("kind").toString().toStdString()
                    << " | " << notice->property("message").toString().toStdString());
    CHECK(notice->property("kind").toString() == QStringLiteral("message"));
    CHECK(notice->property("message").toString() == QStringLiteral("denied:permission-denied"));
    CHECK(opened.size() == 1);
}

#endif

// ===================================================================================================
// 6. Milestone 5 Slice 2: notebooks.list, pages.list, pages.search, pages.move, trash.list/restore
// ===================================================================================================

TEST_CASE("M5 slice 2: notebooks.list reports pageCount and paginates", "[qml][application][m5]") {
    HeadlessFixture f;

    const auto nbA = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("Alpha")}})
                         .result.value(QStringLiteral("notebookId"))
                         .toString();
    const auto nbB = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("Beta")}})
                         .result.value(QStringLiteral("notebookId"))
                         .toString();
    const auto p1 = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("A1")}, {QStringLiteral("notebookId"), nbA}})
                        .result.value(QStringLiteral("pageId"))
                        .toString();
    const auto p2 = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("A2")}, {QStringLiteral("notebookId"), nbA}})
                        .result.value(QStringLiteral("pageId"))
                        .toString();
    REQUIRE_FALSE(p1.isEmpty());
    REQUIRE_FALSE(p2.isEmpty());

    // Full list: 2 default notebooks + Alpha + Beta = 4
    const auto all = f.call(QStringLiteral("notebooks.list"));
    checkConforms(f.dispatcher, QStringLiteral("notebooks.list"), all);
    CHECK(all.result.value(QStringLiteral("total")).toInt() == 4);
    CHECK(all.result.value(QStringLiteral("limit")).toInt() == 50);
    CHECK(all.result.value(QStringLiteral("offset")).toInt() == 0);
    CHECK(all.result.value(QStringLiteral("hasMore")).toBool() == false);

    QHash<QString, int> counts;
    for (const auto& v : all.result.value(QStringLiteral("notebooks")).toArray()) {
        const auto obj = v.toObject();
        counts.insert(obj.value(QStringLiteral("notebookId")).toString(), obj.value(QStringLiteral("pageCount")).toInt());
    }
    CHECK(counts.value(nbA) == 2);
    CHECK(counts.value(nbB) == 0);

    // Deleting a page decrements pageCount (trashed pages are excluded)
    REQUIRE(f.call(QStringLiteral("pages.delete"), {{QStringLiteral("pageId"), p2}}).ok);
    const auto afterDel = f.call(QStringLiteral("notebooks.list"));
    REQUIRE(afterDel.ok);
    for (const auto& v : afterDel.result.value(QStringLiteral("notebooks")).toArray()) {
        const auto obj = v.toObject();
        if (obj.value(QStringLiteral("notebookId")).toString() == nbA) {
            CHECK(obj.value(QStringLiteral("pageCount")).toInt() == 1);
        }
    }

    // Pagination
    const auto page1 = f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 0}});
    checkConforms(f.dispatcher, QStringLiteral("notebooks.list"), page1);
    CHECK(page1.result.value(QStringLiteral("notebooks")).toArray().size() == 2);
    CHECK(page1.result.value(QStringLiteral("total")).toInt() == 4);
    CHECK(page1.result.value(QStringLiteral("hasMore")).toBool() == true);

    const auto page2 = f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 2}});
    checkConforms(f.dispatcher, QStringLiteral("notebooks.list"), page2);
    CHECK(page2.result.value(QStringLiteral("notebooks")).toArray().size() == 2);
    CHECK(page2.result.value(QStringLiteral("hasMore")).toBool() == false);

    const auto pastEnd = f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 10}});
    checkConforms(f.dispatcher, QStringLiteral("notebooks.list"), pastEnd);
    CHECK(pastEnd.result.value(QStringLiteral("notebooks")).toArray().isEmpty());
    CHECK(pastEnd.result.value(QStringLiteral("hasMore")).toBool() == false);

    // Invalid params
    CHECK(codeOf(f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("limit"), 0}})) == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("limit"), 201}})) == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("offset"), -1}})) == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("notebooks.list"), {{QStringLiteral("extra"), true}})) == QStringLiteral("invalid-arguments"));
}

TEST_CASE("M5 slice 2: pages.list filters by notebook, parent, loose, and paginates", "[qml][application][m5]") {
    HeadlessFixture f;

    const auto nbId = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("ListNB")}})
                          .result.value(QStringLiteral("notebookId"))
                          .toString();
    const auto parentId = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Parent")}, {QStringLiteral("notebookId"), nbId}})
                              .result.value(QStringLiteral("pageId"))
                              .toString();
    const auto childId = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Child")}, {QStringLiteral("parentPageId"), parentId}})
                             .result.value(QStringLiteral("pageId"))
                             .toString();
    const auto looseId = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("LooseNote")}, {QStringLiteral("loose"), true}})
                             .result.value(QStringLiteral("pageId"))
                             .toString();
    const auto looseChildId = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("LooseChild")}, {QStringLiteral("parentPageId"), looseId}})
                                  .result.value(QStringLiteral("pageId"))
                                  .toString();
    REQUIRE_FALSE(looseChildId.isEmpty());

    // Filter by notebookId
    const auto byNb = f.call(QStringLiteral("pages.list"), {{QStringLiteral("notebookId"), nbId}});
    checkConforms(f.dispatcher, QStringLiteral("pages.list"), byNb);
    CHECK(byNb.result.value(QStringLiteral("total")).toInt() == 2);
    const auto nbPages = byNb.result.value(QStringLiteral("pages")).toArray();
    REQUIRE(nbPages.size() == 2);

    // Filter by parentPageId
    const auto byParent = f.call(QStringLiteral("pages.list"), {{QStringLiteral("parentPageId"), parentId}});
    checkConforms(f.dispatcher, QStringLiteral("pages.list"), byParent);
    CHECK(byParent.result.value(QStringLiteral("total")).toInt() == 1);
    const auto childObj = byParent.result.value(QStringLiteral("pages")).toArray().at(0).toObject();
    CHECK(childObj.value(QStringLiteral("pageId")).toString() == childId);
    CHECK(childObj.value(QStringLiteral("parentId")).toString() == parentId);
    CHECK(childObj.value(QStringLiteral("notebookId")).toString() == nbId);
    CHECK(childObj.value(QStringLiteral("depth")).toInt() == 1);
    CHECK(childObj.value(QStringLiteral("kind")).toString() == QStringLiteral("note"));
    CHECK(childObj.value(QStringLiteral("readOnly")).toBool() == false);

    // Filter by loose: true (only top-level loose pages: notebookId empty AND parentId empty)
    const auto byLoose = f.call(QStringLiteral("pages.list"), {{QStringLiteral("loose"), true}});
    checkConforms(f.dispatcher, QStringLiteral("pages.list"), byLoose);
    CHECK(byLoose.result.value(QStringLiteral("total")).toInt() == 1);
    const auto looseObj = byLoose.result.value(QStringLiteral("pages")).toArray().at(0).toObject();
    CHECK(looseObj.value(QStringLiteral("pageId")).toString() == looseId);
    CHECK(looseObj.value(QStringLiteral("notebookId")).isNull());
    CHECK(looseObj.value(QStringLiteral("parentId")).isNull());

    // Built-in page metadata appears accurately in unfiltered list
    const auto all = f.call(QStringLiteral("pages.list"));
    checkConforms(f.dispatcher, QStringLiteral("pages.list"), all);
    bool sawBuiltIn = false;
    for (const auto& v : all.result.value(QStringLiteral("pages")).toArray()) {
        const auto obj = v.toObject();
        if (obj.value(QStringLiteral("pageId")).toString() == QStringLiteral("default-template-variables")) {
            sawBuiltIn = true;
            CHECK(obj.value(QStringLiteral("kind")).toString() == QStringLiteral("built-in"));
            CHECK(obj.value(QStringLiteral("readOnly")).toBool() == true);
        }
    }
    CHECK(sawBuiltIn);

    // Pagination
    const auto pSlice = f.call(QStringLiteral("pages.list"), {{QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 1}});
    checkConforms(f.dispatcher, QStringLiteral("pages.list"), pSlice);
    CHECK(pSlice.result.value(QStringLiteral("pages")).toArray().size() == 2);
    CHECK(pSlice.result.value(QStringLiteral("offset")).toInt() == 1);
    CHECK(pSlice.result.value(QStringLiteral("limit")).toInt() == 2);
    CHECK(pSlice.result.value(QStringLiteral("hasMore")).toBool() == true);

    // Conflicting filters rejected
    CHECK(codeOf(f.call(QStringLiteral("pages.list"), {{QStringLiteral("loose"), true}, {QStringLiteral("notebookId"), nbId}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.list"), {{QStringLiteral("loose"), true}, {QStringLiteral("parentPageId"), parentId}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.list"), {{QStringLiteral("notebookId"), QStringLiteral("   ")}}))
          == QStringLiteral("invalid-arguments"));
}

TEST_CASE("M5 slice 2: pages.search searches saved content with pagination and validation", "[qml][application][m5]") {
    HeadlessFixture f;

    const QString p1 = f.createPageWithMarkdown(QStringLiteral("Quantum Notes"), QStringLiteral("Intro paragraph\n\nQuantum entanglement details\n"));
    const QString p2 = f.createPageWithMarkdown(QStringLiteral("Plain Title"), QStringLiteral("Mentions quantum mechanics here\n"));
    const QString p3 = f.createPageWithMarkdown(QStringLiteral("Quantum Title Only"), QStringLiteral("Nothing relevant in body\n"));
    REQUIRE_FALSE(p1.isEmpty());
    REQUIRE_FALSE(p2.isEmpty());
    REQUIRE_FALSE(p3.isEmpty());

    // Search with surrounding whitespace trimmed
    const auto found = f.call(QStringLiteral("pages.search"), {{QStringLiteral("query"), QStringLiteral("  quantum  ")}});
    checkConforms(f.dispatcher, QStringLiteral("pages.search"), found);
    CHECK(found.result.value(QStringLiteral("query")).toString() == QStringLiteral("quantum"));
    CHECK(found.result.value(QStringLiteral("scope")).toString() == QStringLiteral("saved"));
    CHECK(found.result.value(QStringLiteral("total")).toInt() == 3);
    CHECK(found.result.value(QStringLiteral("hasMore")).toBool() == false);
    CHECK(found.result.value(QStringLiteral("results")).toArray().size() == 3);

    // Pagination
    const auto slice1 = f.call(QStringLiteral("pages.search"),
                               {{QStringLiteral("query"), QStringLiteral("quantum")}, {QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 0}});
    checkConforms(f.dispatcher, QStringLiteral("pages.search"), slice1);
    CHECK(slice1.result.value(QStringLiteral("results")).toArray().size() == 2);
    CHECK(slice1.result.value(QStringLiteral("total")).toInt() == 3);
    CHECK(slice1.result.value(QStringLiteral("hasMore")).toBool() == true);

    const auto slice2 = f.call(QStringLiteral("pages.search"),
                               {{QStringLiteral("query"), QStringLiteral("quantum")}, {QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 2}});
    checkConforms(f.dispatcher, QStringLiteral("pages.search"), slice2);
    CHECK(slice2.result.value(QStringLiteral("results")).toArray().size() == 1);
    CHECK(slice2.result.value(QStringLiteral("hasMore")).toBool() == false);

    // Trashed page disappears from search
    REQUIRE(f.call(QStringLiteral("pages.delete"), {{QStringLiteral("pageId"), p3}}).ok);
    const auto afterTrash = f.call(QStringLiteral("pages.search"), {{QStringLiteral("query"), QStringLiteral("quantum")}});
    REQUIRE(afterTrash.ok);
    CHECK(afterTrash.result.value(QStringLiteral("total")).toInt() == 2);

    // Validation errors
    CHECK(codeOf(f.call(QStringLiteral("pages.search"), {{QStringLiteral("query"), QStringLiteral("   ")}})) == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.search"), {{QStringLiteral("query"), QString()}})) == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.search"), {})) == QStringLiteral("invalid-arguments"));
}

TEST_CASE("M5 slice 2: pages.move moves to notebook, parent, and loose, and rejects cycles and read-only", "[qml][application][m5]") {
    HeadlessFixture f;

    const auto nb1 = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("NB1")}})
                         .result.value(QStringLiteral("notebookId"))
                         .toString();
    const auto nb2 = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("NB2")}})
                         .result.value(QStringLiteral("notebookId"))
                         .toString();
    const auto root = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Root")}, {QStringLiteral("notebookId"), nb1}})
                          .result.value(QStringLiteral("pageId"))
                          .toString();
    const auto child = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Child")}, {QStringLiteral("parentPageId"), root}})
                           .result.value(QStringLiteral("pageId"))
                           .toString();
    const auto grand = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Grand")}, {QStringLiteral("parentPageId"), child}})
                           .result.value(QStringLiteral("pageId"))
                           .toString();
    const auto targetParent = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("TargetParent")}, {QStringLiteral("notebookId"), nb2}})
                                  .result.value(QStringLiteral("pageId"))
                                  .toString();

    // 1. Move root (+ subtree) to notebook nb2
    const auto toNb = f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("notebookId"), nb2}});
    checkConforms(f.dispatcher, QStringLiteral("pages.move"), toNb);
    CHECK(toNb.result.value(QStringLiteral("pageId")).toString() == root);
    CHECK(toNb.result.value(QStringLiteral("notebookId")).toString() == nb2);
    CHECK(toNb.result.value(QStringLiteral("parentId")).isNull());
    CHECK(toNb.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    CHECK(f.store.getPage(child).value(QStringLiteral("notebookId")).toString() == nb2);
    CHECK(f.store.getPage(grand).value(QStringLiteral("notebookId")).toString() == nb2);

    // 2. Move root (+ subtree) under targetParent
    const auto toParent = f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("parentPageId"), targetParent}});
    checkConforms(f.dispatcher, QStringLiteral("pages.move"), toParent);
    CHECK(toParent.result.value(QStringLiteral("notebookId")).toString() == nb2);
    CHECK(toParent.result.value(QStringLiteral("parentId")).toString() == targetParent);
    CHECK(toParent.result.value(QStringLiteral("depth")).toInt() >= 1);
    CHECK(f.store.getPage(child).value(QStringLiteral("parentId")).toString() == root);
    CHECK(f.store.getPage(child).value(QStringLiteral("depth")).toInt() == toParent.result.value(QStringLiteral("depth")).toInt() + 1);

    // 3. Move root (+ subtree) to loose
    const auto toLoose = f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("loose"), true}});
    checkConforms(f.dispatcher, QStringLiteral("pages.move"), toLoose);
    CHECK(toLoose.result.value(QStringLiteral("notebookId")).isNull());
    CHECK(toLoose.result.value(QStringLiteral("parentId")).isNull());
    CHECK(toLoose.result.value(QStringLiteral("depth")).toInt() == 0);
    CHECK(f.store.getPage(child).value(QStringLiteral("notebookId")).toString().isEmpty());
    CHECK(f.store.getPage(child).value(QStringLiteral("parentId")).toString() == root);
    CHECK(f.store.getPage(child).value(QStringLiteral("depth")).toInt() == 1);
    CHECK(f.store.getPage(grand).value(QStringLiteral("notebookId")).toString().isEmpty());
    CHECK(f.store.getPage(grand).value(QStringLiteral("depth")).toInt() == 2);

    // 4. Cycle rejections: self and descendant
    const auto selfCycle = f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("parentPageId"), root}});
    CHECK(codeOf(selfCycle) == QStringLiteral("invalid-arguments"));
    CHECK(reasonOf(selfCycle) == QStringLiteral("cycle"));

    const auto descCycle = f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("parentPageId"), grand}});
    CHECK(codeOf(descCycle) == QStringLiteral("invalid-arguments"));
    CHECK(reasonOf(descCycle) == QStringLiteral("cycle"));

    // 5. Destination validation: 0 or >1 destinations
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}})) == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("notebookId"), nb1}, {QStringLiteral("loose"), true}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("notebookId"), nb1}, {QStringLiteral("parentPageId"), targetParent}}))
          == QStringLiteral("invalid-arguments"));

    // 6. Not found
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), QStringLiteral("missing")}, {QStringLiteral("loose"), true}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("notebookId"), QStringLiteral("missing-nb")}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), root}, {QStringLiteral("parentPageId"), QStringLiteral("missing-parent")}}))
          == QStringLiteral("not-found"));

    // 7. Built-in and file pages rejected (as source and as target parent)
    const auto builtInMove = f.call(QStringLiteral("pages.move"),
                                    {{QStringLiteral("pageId"), QStringLiteral("default-template-variables")}, {QStringLiteral("loose"), true}});
    CHECK(codeOf(builtInMove) == QStringLiteral("read-only"));
    CHECK(reasonOf(builtInMove) == QStringLiteral("built-in"));

    const auto underBuiltIn = f.call(QStringLiteral("pages.move"),
                                     {{QStringLiteral("pageId"), root}, {QStringLiteral("parentPageId"), QStringLiteral("default-template-variables")}});
    CHECK(codeOf(underBuiltIn) == QStringLiteral("read-only"));

    const QString filePageId = f.createFilePage(QStringLiteral("move.md"), QStringLiteral("# File\n"));
    const QString wsRoot = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("WsRoot")}, {QStringLiteral("loose"), true}})
                               .result.value(QStringLiteral("pageId"))
                               .toString();
    REQUIRE_FALSE(wsRoot.isEmpty());
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), filePageId}, {QStringLiteral("loose"), true}}))
          == QStringLiteral("read-only"));
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), wsRoot}, {QStringLiteral("parentPageId"), filePageId}}))
          == QStringLiteral("read-only"));
}

TEST_CASE("M5 slice 2: trash.list and trash.restore round-trip deleted subtrees and check capabilities", "[qml][application][m5]") {
    HeadlessFixture f;

    // Initially empty
    const auto empty = f.call(QStringLiteral("trash.list"));
    checkConforms(f.dispatcher, QStringLiteral("trash.list"), empty);
    CHECK(empty.result.value(QStringLiteral("items")).toArray().isEmpty());
    CHECK(empty.result.value(QStringLiteral("total")).toInt() == 0);
    CHECK(empty.result.value(QStringLiteral("hasMore")).toBool() == false);

    // Create parent + child, plus two standalone pages, then delete them
    const auto nbId = f.call(QStringLiteral("notebooks.create"), {{QStringLiteral("name"), QStringLiteral("TrashNB")}})
                          .result.value(QStringLiteral("notebookId"))
                          .toString();
    const auto parentId = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("TrashedRoot")}, {QStringLiteral("notebookId"), nbId}})
                              .result.value(QStringLiteral("pageId"))
                              .toString();
    const auto childId = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("TrashedChild")}, {QStringLiteral("parentPageId"), parentId}})
                             .result.value(QStringLiteral("pageId"))
                             .toString();
    const auto solo1 = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Solo1")}, {QStringLiteral("loose"), true}})
                           .result.value(QStringLiteral("pageId"))
                           .toString();
    const auto solo2 = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Solo2")}, {QStringLiteral("loose"), true}})
                           .result.value(QStringLiteral("pageId"))
                           .toString();

    REQUIRE(f.call(QStringLiteral("pages.delete"), {{QStringLiteral("pageId"), parentId}}).ok);
    REQUIRE(f.call(QStringLiteral("pages.delete"), {{QStringLiteral("pageId"), solo1}}).ok);
    REQUIRE(f.call(QStringLiteral("pages.delete"), {{QStringLiteral("pageId"), solo2}}).ok);

    // Verify trash.list sees 3 root items, with pageCount == 2 for parentId
    const auto listed = f.call(QStringLiteral("trash.list"));
    checkConforms(f.dispatcher, QStringLiteral("trash.list"), listed);
    CHECK(listed.result.value(QStringLiteral("total")).toInt() == 3);
    CHECK(listed.result.value(QStringLiteral("hasMore")).toBool() == false);
    bool foundParent = false;
    for (const auto& v : listed.result.value(QStringLiteral("items")).toArray()) {
        const auto obj = v.toObject();
        if (obj.value(QStringLiteral("pageId")).toString() == parentId) {
            foundParent = true;
            CHECK(obj.value(QStringLiteral("title")).toString() == QStringLiteral("TrashedRoot"));
            CHECK(obj.value(QStringLiteral("notebookId")).toString() == nbId);
            CHECK(obj.value(QStringLiteral("parentId")).isNull());
            CHECK(obj.value(QStringLiteral("pageCount")).toInt() == 2);
            CHECK_FALSE(obj.value(QStringLiteral("trashedAt")).toString().isEmpty());
        }
    }
    CHECK(foundParent);

    // Pagination on trash.list
    const auto page1 = f.call(QStringLiteral("trash.list"), {{QStringLiteral("limit"), 2}, {QStringLiteral("offset"), 0}});
    checkConforms(f.dispatcher, QStringLiteral("trash.list"), page1);
    CHECK(page1.result.value(QStringLiteral("items")).toArray().size() == 2);
    CHECK(page1.result.value(QStringLiteral("hasMore")).toBool() == true);

    // Restore parentId -> both parentId and childId return to the workspace
    const auto restored = f.call(QStringLiteral("trash.restore"), {{QStringLiteral("pageId"), parentId}});
    checkConforms(f.dispatcher, QStringLiteral("trash.restore"), restored);
    CHECK(restored.result.value(QStringLiteral("pageId")).toString() == parentId);
    CHECK(restored.result.value(QStringLiteral("restored")).toBool() == true);
    CHECK(restored.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));

    CHECK(f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), parentId}}).ok);
    CHECK(f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), childId}}).ok);
    CHECK(f.call(QStringLiteral("trash.list")).result.value(QStringLiteral("total")).toInt() == 2);

    // Restoring again or unknown id -> not-found; blank -> invalid-arguments
    CHECK(codeOf(f.call(QStringLiteral("trash.restore"), {{QStringLiteral("pageId"), parentId}})) == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("trash.restore"), {{QStringLiteral("pageId"), QStringLiteral("no-such")}})) == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("trash.restore"), {{QStringLiteral("pageId"), QStringLiteral("   ")}})) == QStringLiteral("invalid-arguments"));

    // Capability enforcement: workspace.read allows list/search, denies move/restore
    auto readOnly = f.ctx();
    readOnly.capabilities = {capability::kWorkspaceRead};
    CHECK(f.call(QStringLiteral("notebooks.list"), {}, &readOnly).ok);
    CHECK(f.call(QStringLiteral("pages.list"), {}, &readOnly).ok);
    CHECK(f.call(QStringLiteral("pages.search"), {{QStringLiteral("query"), QStringLiteral("TrashedRoot")}}, &readOnly).ok);
    CHECK(f.call(QStringLiteral("trash.list"), {}, &readOnly).ok);
    CHECK(codeOf(f.call(QStringLiteral("pages.move"), {{QStringLiteral("pageId"), parentId}, {QStringLiteral("loose"), true}}, &readOnly))
          == QStringLiteral("permission-denied"));
    CHECK(codeOf(f.call(QStringLiteral("trash.restore"), {{QStringLiteral("pageId"), solo1}}, &readOnly))
          == QStringLiteral("permission-denied"));
}

// ===================================================================================================
// 6. Milestone 5 Slice 3: Rich block types & atomic documents.edit ([qml][application][m5])
// ===================================================================================================

TEST_CASE("M5 slice 3 headless: rich block types (heading 1..6, todo, quote, divider) in blocks.insert and blocks.update",
          "[qml][application][m5]") {
    HeadlessFixture f;
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("RichBlocks"), QStringLiteral("Anchor paragraph\n"));

    auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString rev0 = listed.result.value(QStringLiteral("revision")).toString();
    const QString h0 = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();

    // Insert all rich types including headings 1..6, checked/unchecked todo, multi-line quote, and divider.
    QJsonArray toInsert{
        QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("H1")}, {QStringLiteral("headingLevel"), 1}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("H4")}, {QStringLiteral("headingLevel"), 4}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("H6")}, {QStringLiteral("headingLevel"), 6}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("DefaultH1")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("todo")}, {QStringLiteral("text"), QStringLiteral("Open task")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("todo")}, {QStringLiteral("text"), QStringLiteral("Done task")}, {QStringLiteral("checked"), true}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("quote")}, {QStringLiteral("text"), QStringLiteral("Line one\nLine two")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("divider")}},
    };
    const auto ins = f.call(QStringLiteral("blocks.insert"),
                            {{QStringLiteral("pageId"), pageId},
                             {QStringLiteral("position"), QStringLiteral("after")},
                             {QStringLiteral("target"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("block")}, {QStringLiteral("handle"), h0}}},
                             {QStringLiteral("expectedRevision"), rev0},
                             {QStringLiteral("blocks"), toInsert}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.insert"), ins);
    REQUIRE(ins.result.value(QStringLiteral("inserted")).toArray().size() == 8);

    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const auto blocks = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(blocks.size() == 9);
    CHECK(blocks.at(1).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("heading"));
    CHECK(blocks.at(1).toObject().value(QStringLiteral("headingLevel")).toInt() == 1);
    CHECK(blocks.at(2).toObject().value(QStringLiteral("headingLevel")).toInt() == 4);
    CHECK(blocks.at(3).toObject().value(QStringLiteral("headingLevel")).toInt() == 6);
    CHECK(blocks.at(4).toObject().value(QStringLiteral("headingLevel")).toInt() == 1);
    CHECK(blocks.at(4).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("DefaultH1"));
    CHECK(blocks.at(5).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("todo"));
    CHECK(blocks.at(5).toObject().value(QStringLiteral("checked")).toBool() == false);
    CHECK(blocks.at(6).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("todo"));
    CHECK(blocks.at(6).toObject().value(QStringLiteral("checked")).toBool() == true);
    CHECK(blocks.at(7).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("quote"));
    CHECK(blocks.at(7).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Line one\nLine two"));
    CHECK(blocks.at(8).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("divider"));

    // Update anchor paragraph -> heading level 5 -> todo checked -> quote -> divider
    QString rev = listed.result.value(QStringLiteral("revision")).toString();
    QString anchorH = blocks.at(0).toObject().value(QStringLiteral("handle")).toString();

    auto u1 = f.call(QStringLiteral("blocks.update"),
                     {{QStringLiteral("pageId"), pageId},
                      {QStringLiteral("handle"), anchorH},
                      {QStringLiteral("expectedRevision"), rev},
                      {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")},
                                                            {QStringLiteral("text"), QStringLiteral("Updated H5")},
                                                            {QStringLiteral("headingLevel"), 5}}}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.update"), u1);
    CHECK(u1.result.value(QStringLiteral("type")).toString() == QStringLiteral("heading"));
    rev = u1.result.value(QStringLiteral("revision")).toString();
    anchorH = u1.result.value(QStringLiteral("handle")).toString();

    auto u2 = f.call(QStringLiteral("blocks.update"),
                     {{QStringLiteral("pageId"), pageId},
                      {QStringLiteral("handle"), anchorH},
                      {QStringLiteral("expectedRevision"), rev},
                      {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("divider")}}}});
    checkConforms(f.dispatcher, QStringLiteral("blocks.update"), u2);
    CHECK(u2.result.value(QStringLiteral("type")).toString() == QStringLiteral("divider"));

    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    CHECK(listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("divider"));

    // Validation rejections: invalid headingLevel, wrong fields, multiline heading/todo, blank line in quote
    rev = listed.result.value(QStringLiteral("revision")).toString();
    anchorH = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();
    const auto badUpdate = [&](const QJsonObject& blockObj) {
        return f.call(QStringLiteral("blocks.update"),
                      {{QStringLiteral("pageId"), pageId},
                       {QStringLiteral("handle"), anchorH},
                       {QStringLiteral("expectedRevision"), rev},
                       {QStringLiteral("block"), blockObj}});
    };
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("x")}, {QStringLiteral("headingLevel"), 7}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("x")}, {QStringLiteral("headingLevel"), 0}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("x")}, {QStringLiteral("headingLevel"), 2}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("x")}, {QStringLiteral("language"), QStringLiteral("py")}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("divider")}, {QStringLiteral("text"), QStringLiteral("nope")}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("a\nb")}, {QStringLiteral("headingLevel"), 2}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("todo")}, {QStringLiteral("text"), QStringLiteral("a\nb")}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(badUpdate({{QStringLiteral("type"), QStringLiteral("quote")}, {QStringLiteral("text"), QStringLiteral("a\n\nb")}}))
          == QStringLiteral("invalid-arguments"));
}

TEST_CASE("M5 slice 3 live BlockEditor: rich block types round-trip cleanly", "[qml][application][live-document][m5]") {
    auto host = makeLiveHost();
    host->seed(QStringLiteral("Start\n"));
    host->load(QStringLiteral("a"));
    REQUIRE(host->blockCount() == 1);

    const auto listed = host->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    REQUIRE(listed.ok);
    const QString rev = listed.result.value(QStringLiteral("revision")).toString();
    const QString h0 = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();

    const auto ins = host->request(
        QStringLiteral("blocks.insert"),
        {{QStringLiteral("pageId"), QStringLiteral("p1")},
         {QStringLiteral("position"), QStringLiteral("after")},
         {QStringLiteral("target"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("block")}, {QStringLiteral("handle"), h0}}},
         {QStringLiteral("expectedRevision"), rev},
         {QStringLiteral("blocks"), QJsonArray{
             QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("Subhead")}, {QStringLiteral("headingLevel"), 4}},
             QJsonObject{{QStringLiteral("type"), QStringLiteral("todo")}, {QStringLiteral("text"), QStringLiteral("Ship it")}, {QStringLiteral("checked"), true}},
             QJsonObject{{QStringLiteral("type"), QStringLiteral("quote")}, {QStringLiteral("text"), QStringLiteral("Quoted")}},
             QJsonObject{{QStringLiteral("type"), QStringLiteral("divider")}},
         }}});
    checkConforms(host->dispatcher, QStringLiteral("blocks.insert"), ins);
    REQUIRE(host->blockCount() == 5);
    CHECK(host->blockTypeAt(1) == QStringLiteral("heading"));
    CHECK(host->rowAt(1).value(QStringLiteral("headingLevel")).toInt() == 4);
    CHECK(host->blockTypeAt(2) == QStringLiteral("todo"));
    CHECK(host->rowAt(2).value(QStringLiteral("checked")).toBool() == true);
    CHECK(host->blockTypeAt(3) == QStringLiteral("quote"));
    CHECK(host->contentAt(3) == QStringLiteral("Quoted"));
    CHECK(host->blockTypeAt(4) == QStringLiteral("divider"));

    // Update row 0 to heading level 6 and verify blocks.list round-trip
    const QString rev2 = ins.result.value(QStringLiteral("revision")).toString();
    const auto upd = host->request(
        QStringLiteral("blocks.update"),
        {{QStringLiteral("pageId"), QStringLiteral("p1")},
         {QStringLiteral("handle"), h0},
         {QStringLiteral("expectedRevision"), rev2},
         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")},
                                               {QStringLiteral("text"), QStringLiteral("Tiny H6")},
                                               {QStringLiteral("headingLevel"), 6}}}});
    checkConforms(host->dispatcher, QStringLiteral("blocks.update"), upd);
    CHECK(host->blockTypeAt(0) == QStringLiteral("heading"));
    CHECK(host->rowAt(0).value(QStringLiteral("headingLevel")).toInt() == 6);
}

TEST_CASE("M5 slice 3 headless: documents.edit atomic batch, limits, and rollback on error", "[qml][application][m5]") {
    HeadlessFixture f;
    const QString initial = QStringLiteral("Alpha\n\nBeta\n\nGamma\n");
    const QString pageId = f.createPageWithMarkdown(QStringLiteral("BatchHeadless"), initial);

    auto listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const QString rev0 = listed.result.value(QStringLiteral("revision")).toString();
    const auto b0 = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(b0.size() == 3);
    const QString h0 = b0.at(0).toObject().value(QStringLiteral("handle")).toString();
    const QString h1 = b0.at(1).toObject().value(QStringLiteral("handle")).toString();
    const QString h2 = b0.at(2).toObject().value(QStringLiteral("handle")).toString();

    // 1. Atomic rollback: step 1 deletes h1, step 2 tries to update h1 -> stale-target, page untouched!
    const auto failDeleted = f.call(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), pageId},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h1}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h1},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("Nope")}}}},
         }}});
    CHECK(codeOf(failDeleted) == QStringLiteral("stale-target"));
    CHECK(reasonOf(failDeleted) == QStringLiteral("block-deleted"));
    CHECK(f.store.getPageContentMarkdown(pageId) == initial);

    // 2. Atomic rollback: step 1 valid, step 2 invalid block (reserved zinc-repl language) -> invalid-arguments, page untouched!
    const auto failInvalid = f.call(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), pageId},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("Changed")}}}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("insertAfter")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("blocks"), QJsonArray{
                             QJsonObject{{QStringLiteral("type"), QStringLiteral("code")}, {QStringLiteral("text"), QStringLiteral("(+ 1 2)")}, {QStringLiteral("language"), QStringLiteral("zinc-repl")}}}}},
         }}});
    CHECK(codeOf(failInvalid) == QStringLiteral("invalid-arguments"));
    CHECK(f.store.getPageContentMarkdown(pageId) == initial);

    // 3. Stale expectedRevision -> stale-target, page untouched!
    const auto failRev = f.call(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), pageId},
         {QStringLiteral("expectedRevision"), QStringLiteral("r1-00000000000000000000000000000000")},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h2}},
         }}});
    CHECK(codeOf(failRev) == QStringLiteral("stale-target"));
    CHECK(f.store.getPageContentMarkdown(pageId) == initial);

    // 4. Limit exceeded: > 64 operations -> limit-exceeded (maxOperationsPerBatch)
    QJsonArray tooManyOps;
    for (int i = 0; i < 65; ++i) {
        tooManyOps.append(QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h0},
                                      {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("x")}}}});
    }
    const auto limitOps = f.call(QStringLiteral("documents.edit"),
                                 {{QStringLiteral("pageId"), pageId},
                                  {QStringLiteral("expectedRevision"), rev0},
                                  {QStringLiteral("operations"), tooManyOps}});
    CHECK(codeOf(limitOps) == QStringLiteral("limit-exceeded"));
    CHECK(limitOps.error.details.value(QStringLiteral("limit")).toString() == QStringLiteral("maxOperationsPerBatch"));

    // 5. Limit exceeded: total inserted blocks > 64 -> limit-exceeded (maxBlocksPerInsert)
    QJsonArray manyBlocks;
    for (int i = 0; i < 65; ++i) {
        manyBlocks.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("p")}});
    }
    const auto limitBlocks = f.call(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), pageId},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("insertAfter")}, {QStringLiteral("handle"), h0}, {QStringLiteral("blocks"), manyBlocks}},
         }}});
    CHECK(codeOf(limitBlocks) == QStringLiteral("limit-exceeded"));
    CHECK(limitBlocks.error.details.value(QStringLiteral("limit")).toString() == QStringLiteral("maxBlocksPerInsert"));

    // 6. Successful multi-step batch: update h0 -> heading, insertAfter h0 (todo + divider), move h2 before h0, delete h1
    const auto ok = f.call(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), pageId},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("Title")}, {QStringLiteral("headingLevel"), 2}}}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("insertAfter")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("blocks"), QJsonArray{
                             QJsonObject{{QStringLiteral("type"), QStringLiteral("todo")}, {QStringLiteral("text"), QStringLiteral("Check")}, {QStringLiteral("checked"), true}},
                             QJsonObject{{QStringLiteral("type"), QStringLiteral("divider")}},
                         }}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("move")}, {QStringLiteral("handle"), h2},
                         {QStringLiteral("position"), QStringLiteral("before")}, {QStringLiteral("targetHandle"), h0}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h1}},
         }}});
    checkConforms(f.dispatcher, QStringLiteral("documents.edit"), ok);
    CHECK(ok.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    CHECK(ok.result.value(QStringLiteral("appliedCount")).toInt() == 4);
    const auto inserted = ok.result.value(QStringLiteral("inserted")).toArray();
    REQUIRE(inserted.size() == 2);
    CHECK(inserted.at(0).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("todo"));
    CHECK(inserted.at(1).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("divider"));

    // Expected final order: Gamma, ## Title, - [x] Check, ---
    listed = f.call(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(listed.ok);
    const auto after = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(after.size() == 4);
    CHECK(after.at(0).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Gamma"));
    CHECK(after.at(1).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("heading"));
    CHECK(after.at(1).toObject().value(QStringLiteral("headingLevel")).toInt() == 2);
    CHECK(after.at(2).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("todo"));
    CHECK(after.at(2).toObject().value(QStringLiteral("checked")).toBool() == true);
    CHECK(after.at(3).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("divider"));
}

TEST_CASE("M5 slice 3 live BlockEditor: documents.edit is ONE undo step and rolls back cleanly on error",
          "[qml][application][live-document][m5]") {
    auto host = makeLiveHost();
    host->seed(QStringLiteral("One\n\nTwo\n\nThree\n"));
    host->load(QStringLiteral("a"));
    REQUIRE(host->blockCount() == 3);
    const int initialUndo = host->undoIdx();

    auto listed = host->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    REQUIRE(listed.ok);
    const QString rev0 = listed.result.value(QStringLiteral("revision")).toString();
    const auto b0 = listed.result.value(QStringLiteral("blocks")).toArray();
    const QString h0 = b0.at(0).toObject().value(QStringLiteral("handle")).toString();
    const QString h1 = b0.at(1).toObject().value(QStringLiteral("handle")).toString();
    const QString h2 = b0.at(2).toObject().value(QStringLiteral("handle")).toString();

    // 1. Failing batch (step 1 deletes h1, step 2 updates h1): leaves editor 100% untouched!
    const auto failed = host->request(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), QStringLiteral("p1")},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h1}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h1},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("Should not apply")}}}},
         }}});
    CHECK(codeOf(failed) == QStringLiteral("stale-target"));
    CHECK(reasonOf(failed) == QStringLiteral("block-deleted"));
    CHECK_FALSE(host->dirty(QStringLiteral("a")));
    CHECK(host->undoIdx() == initialUndo);
    REQUIRE(host->blockCount() == 3);
    CHECK(host->contentAt(0) == QStringLiteral("One"));
    CHECK(host->contentAt(1) == QStringLiteral("Two"));
    CHECK(host->contentAt(2) == QStringLiteral("Three"));

    // 2. Valid batch: insert + update + move + delete in ONE undo step
    const auto ok = host->request(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), QStringLiteral("p1")},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("insertAfter")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("blocks"), QJsonArray{
                             QJsonObject{{QStringLiteral("type"), QStringLiteral("quote")}, {QStringLiteral("text"), QStringLiteral("Inserted quote")}},
                         }}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("One H3")}, {QStringLiteral("headingLevel"), 3}}}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("move")}, {QStringLiteral("handle"), h2},
                         {QStringLiteral("position"), QStringLiteral("before")}, {QStringLiteral("targetHandle"), h0}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h1}},
         }}});
    checkConforms(host->dispatcher, QStringLiteral("documents.edit"), ok);
    CHECK(ok.result.value(QStringLiteral("durability")).toString() == QStringLiteral("accepted"));
    CHECK(ok.result.value(QStringLiteral("appliedCount")).toInt() == 4);
    CHECK(ok.result.value(QStringLiteral("inserted")).toArray().size() == 1);
    CHECK(host->dirty(QStringLiteral("a")));
    CHECK(host->undoIdx() == initialUndo + 1);

    REQUIRE(host->blockCount() == 3);
    CHECK(host->contentAt(0) == QStringLiteral("Three"));
    CHECK(host->blockTypeAt(1) == QStringLiteral("heading"));
    CHECK(host->contentAt(1) == QStringLiteral("One H3"));
    CHECK(host->rowAt(1).value(QStringLiteral("headingLevel")).toInt() == 3);
    CHECK(host->blockTypeAt(2) == QStringLiteral("quote"));
    CHECK(host->contentAt(2) == QStringLiteral("Inserted quote"));

    // Single Undo reverts the ENTIRE batch!
    QMetaObject::invokeMethod(host->blockModel(), "undo");
    CHECK(host->undoIdx() == initialUndo);
    REQUIRE(host->blockCount() == 3);
    CHECK(host->blockTypeAt(0) == QStringLiteral("paragraph"));
    CHECK(host->contentAt(0) == QStringLiteral("One"));
    CHECK(host->contentAt(1) == QStringLiteral("Two"));
    CHECK(host->contentAt(2) == QStringLiteral("Three"));

    // Single Redo restores the ENTIRE batch!
    QMetaObject::invokeMethod(host->blockModel(), "redo");
    CHECK(host->undoIdx() == initialUndo + 1);
    REQUIRE(host->blockCount() == 3);
    CHECK(host->contentAt(0) == QStringLiteral("Three"));
    CHECK(host->blockTypeAt(1) == QStringLiteral("heading"));
    CHECK(host->contentAt(1) == QStringLiteral("One H3"));
    CHECK(host->blockTypeAt(2) == QStringLiteral("quote"));
}

TEST_CASE("M5 slice 3 live MarkdownEditor: documents.edit is ONE QTextCursor undo step and rolls back cleanly on error",
          "[qml][application][live-document][m5]") {
    auto host = makeLiveHost();
    const QString initial = QStringLiteral("First\n\nSecond\n\nThird\n");
    host->seed(initial);
    host->load(QStringLiteral("m"));
    REQUIRE(host->liveMarkdown() == initial);

    auto listed = host->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    REQUIRE(listed.ok);
    const QString rev0 = listed.result.value(QStringLiteral("revision")).toString();
    const auto b0 = listed.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(b0.size() == 3);
    const QString h0 = b0.at(0).toObject().value(QStringLiteral("handle")).toString();
    const QString h1 = b0.at(1).toObject().value(QStringLiteral("handle")).toString();
    const QString h2 = b0.at(2).toObject().value(QStringLiteral("handle")).toString();

    // 1. Failing batch (step 1 deletes h1, step 2 updates h1): leaves MarkdownEditor untouched!
    const auto failed = host->request(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), QStringLiteral("p1")},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h1}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h1},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("paragraph")}, {QStringLiteral("text"), QStringLiteral("Nope")}}}},
         }}});
    CHECK(codeOf(failed) == QStringLiteral("stale-target"));
    CHECK(host->liveMarkdown() == initial);
    CHECK_FALSE(host->dirty(QStringLiteral("m")));

    // 2. Valid batch: insertAfter h0 (divider), update h0 -> heading, move h2 before h0, delete h1
    const auto ok = host->request(
        QStringLiteral("documents.edit"),
        {{QStringLiteral("pageId"), QStringLiteral("p1")},
         {QStringLiteral("expectedRevision"), rev0},
         {QStringLiteral("operations"), QJsonArray{
             QJsonObject{{QStringLiteral("op"), QStringLiteral("insertAfter")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("blocks"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("divider")}}}}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("update")}, {QStringLiteral("handle"), h0},
                         {QStringLiteral("block"), QJsonObject{{QStringLiteral("type"), QStringLiteral("heading")}, {QStringLiteral("text"), QStringLiteral("Top")}, {QStringLiteral("headingLevel"), 1}}}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("move")}, {QStringLiteral("handle"), h2},
                         {QStringLiteral("position"), QStringLiteral("before")}, {QStringLiteral("targetHandle"), h0}},
             QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")}, {QStringLiteral("handle"), h1}},
         }}});
    checkConforms(host->dispatcher, QStringLiteral("documents.edit"), ok);
    CHECK(ok.result.value(QStringLiteral("appliedCount")).toInt() == 4);
    CHECK(ok.result.value(QStringLiteral("inserted")).toArray().size() == 1);
    CHECK(host->dirty(QStringLiteral("m")));

    const auto afterList = host->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    REQUIRE(afterList.ok);
    const auto afterBlocks = afterList.result.value(QStringLiteral("blocks")).toArray();
    REQUIRE(afterBlocks.size() == 3);
    CHECK(afterBlocks.at(0).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Third"));
    CHECK(afterBlocks.at(1).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("heading"));
    CHECK(afterBlocks.at(1).toObject().value(QStringLiteral("text")).toString() == QStringLiteral("Top"));
    CHECK(afterBlocks.at(2).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("divider"));

    // Single QTextDocument undo reverts the ENTIRE batch!
    auto* area = host->m->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(area);
    const QString afterBatch = host->liveMarkdown();
    QMetaObject::invokeMethod(area, "undo");
    CHECK(host->liveMarkdown() == initial);
    QMetaObject::invokeMethod(area, "redo");
    CHECK(host->liveMarkdown() == afterBatch);
}

// ===================================================================================================
// 8. Milestone 5: selection.get and selection.replace
// ===================================================================================================

TEST_CASE("M5 selection.get: origin, no-selection, and captured UTF-16 selection",
          "[qml][application][m5]") {
    HeadlessFixture f;

    auto dispatchWith = [&](ExecutionContext ctx, const QString& method, const QJsonObject& params = {}) {
        QJsonObject req{{QStringLiteral("apiVersion"), 1},
                        {QStringLiteral("id"), QStringLiteral("sel1")},
                        {QStringLiteral("method"), method},
                        {QStringLiteral("params"), params}};
        return f.dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), ctx);
    };

    // 1. Without origin (even with context.read capability) -> permission-denied
    {
        auto ctx = f.services->context(false);
        ctx.capabilities.insert(capability::kContextRead);
        const auto r = dispatchWith(ctx, QStringLiteral("selection.get"));
        CHECK(codeOf(r) == QStringLiteral("permission-denied"));
    }

    // 2. With origin but no selection snapshot (e.g. REPL cell) -> not-found / no-selection
    {
        auto ctx = f.services->context(false);
        ctx.capabilities.insert(capability::kContextRead);
        Origin o;
        o.pageId = QStringLiteral("p1");
        o.blockHandle = QStringLiteral("bh1.b.abc.1.blk1");
        o.generation = 1;
        ctx.origin = o;
        const auto r = dispatchWith(ctx, QStringLiteral("selection.get"));
        CHECK(codeOf(r) == QStringLiteral("not-found"));
        CHECK(reasonOf(r) == QStringLiteral("no-selection"));
    }

    // 3. With captured selection (UTF-16 offsets, including surrogate pair before selection)
    {
        auto ctx = f.services->context(false);
        ctx.capabilities.insert(capability::kContextRead);
        Origin o;
        o.pageId = QStringLiteral("p1");
        o.blockHandle = QStringLiteral("bh1.b.reg1.1.blk1");
        o.generation = 2;
        SelectionContext sel;
        sel.anchorId = QStringLiteral("blk1");
        sel.text = QStringLiteral("world");
        sel.start = 9;   // e.g. after "😀 hello " (2 + 7 UTF-16 code units)
        sel.end = 14;
        sel.editable = true;
        o.selection = sel;
        ctx.origin = o;
        const auto r = dispatchWith(ctx, QStringLiteral("selection.get"));
        checkConforms(f.dispatcher, QStringLiteral("selection.get"), r);
        CHECK(r.result.value(QStringLiteral("workspace")).toString() == ctx.services.workspace->token());
        CHECK(r.result.value(QStringLiteral("pageId")).toString() == QStringLiteral("p1"));
        CHECK(r.result.value(QStringLiteral("blockHandle")).toString() == QStringLiteral("bh1.b.reg1.1.blk1"));
        CHECK(r.result.value(QStringLiteral("text")).toString() == QStringLiteral("world"));
        CHECK(r.result.value(QStringLiteral("start")).toInt() == 9);
        CHECK(r.result.value(QStringLiteral("end")).toInt() == 14);
        CHECK(r.result.value(QStringLiteral("editable")).toBool() == true);
    }

    // 4. MarkdownEditor-style selection (empty blockHandle -> null in JSON)
    {
        auto ctx = f.services->context(false);
        ctx.capabilities.insert(capability::kContextRead);
        Origin o;
        o.pageId = QStringLiteral("p1");
        SelectionContext sel;
        sel.text = QStringLiteral("md");
        sel.start = 0;
        sel.end = 2;
        sel.editable = false;
        o.selection = sel;
        ctx.origin = o;
        const auto r = dispatchWith(ctx, QStringLiteral("selection.get"));
        checkConforms(f.dispatcher, QStringLiteral("selection.get"), r);
        CHECK(r.result.value(QStringLiteral("blockHandle")).isNull());
        CHECK(r.result.value(QStringLiteral("editable")).toBool() == false);
    }

    // 5. Headless selection.replace -> unsupported-operation (no live editor)
    {
        const auto p = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Sel")}, {QStringLiteral("loose"), true}});
        REQUIRE(p.ok);
        const QString pid = p.result.value(QStringLiteral("pageId")).toString();
        auto ctx = f.services->context(false);
        Origin o;
        o.pageId = pid;
        SelectionContext sel;
        sel.text = QStringLiteral("x");
        sel.start = 0;
        sel.end = 1;
        sel.editable = true;
        o.selection = sel;
        ctx.origin = o;
        const auto r = dispatchWith(ctx, QStringLiteral("selection.replace"), {{QStringLiteral("text"), QStringLiteral("y")}});
        CHECK(codeOf(r) == QStringLiteral("unsupported-operation"));
    }
}

TEST_CASE("M5 selection.replace: live BlockEditor single-step undo, flush, stale-target, read-only",
          "[qml][application][live-document][m5]") {
    auto host = makeLiveHost();
    host->seed(QStringLiteral("Hello world today\n\nSecond block\n"));
    host->load(QStringLiteral("a"));
    REQUIRE(host->blockCount() == 2);
    const int initialUndo = host->undoIdx();

    auto listed = host->request(QStringLiteral("blocks.list"), {{QStringLiteral("pageId"), QStringLiteral("p1")}});
    REQUIRE(listed.ok);
    const QString handle0 = listed.result.value(QStringLiteral("blocks")).toArray().at(0).toObject().value(QStringLiteral("handle")).toString();
    const QString blockId0 = host->blockIdAt(0);

    auto callReplace = [&](const Origin& origin, const QJsonObject& params) {
        auto ctx = host->services->context(false);
        ctx.origin = origin;
        QJsonObject req{{QStringLiteral("apiVersion"), 1},
                        {QStringLiteral("id"), QStringLiteral("sr1")},
                        {QStringLiteral("method"), QStringLiteral("selection.replace")},
                        {QStringLiteral("params"), params}};
        return host->dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), ctx);
    };

    // 1. Replace "world" (6..11) with "Zinc" in ONE undo step
    Origin origin;
    origin.pageId = QStringLiteral("p1");
    origin.blockHandle = handle0;
    origin.selection = SelectionContext{blockId0, QStringLiteral("world"), 6, 11, true};

    const auto ok = callReplace(origin, {{QStringLiteral("text"), QStringLiteral("Zinc")}});
    checkConforms(host->dispatcher, QStringLiteral("selection.replace"), ok);
    CHECK(ok.result.value(QStringLiteral("pageId")).toString() == QStringLiteral("p1"));
    CHECK(ok.result.value(QStringLiteral("durability")).toString() == QStringLiteral("accepted"));
    CHECK(ok.result.value(QStringLiteral("replaced")).toBool() == true);
    CHECK(host->contentAt(0) == QStringLiteral("Hello Zinc today"));
    CHECK(host->dirty(QStringLiteral("a")));
    CHECK(host->undoIdx() == initialUndo + 1);

    // Single undo restores original; single redo reapplies
    QMetaObject::invokeMethod(host->blockModel(), "undo");
    CHECK(host->undoIdx() == initialUndo);
    CHECK(host->contentAt(0) == QStringLiteral("Hello world today"));
    QMetaObject::invokeMethod(host->blockModel(), "redo");
    CHECK(host->undoIdx() == initialUndo + 1);
    CHECK(host->contentAt(0) == QStringLiteral("Hello Zinc today"));

    // 2. Stale text: re-running with the old captured text ("world") returns stale-target
    const auto stale = callReplace(origin, {{QStringLiteral("text"), QStringLiteral("Again")}});
    CHECK(codeOf(stale) == QStringLiteral("stale-target"));
    CHECK(reasonOf(stale) == QStringLiteral("selection-changed"));
    CHECK(host->contentAt(0) == QStringLiteral("Hello Zinc today"));

    // 3. flush: true persists to DataStore
    Origin origin2 = origin;
    origin2.selection = SelectionContext{blockId0, QStringLiteral("Zinc"), 6, 10, true};
    const auto flushed = callReplace(origin2, {{QStringLiteral("text"), QStringLiteral("ZINC")}, {QStringLiteral("flush"), true}});
    checkConforms(host->dispatcher, QStringLiteral("selection.replace"), flushed);
    CHECK(flushed.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    CHECK(host->contentAt(0) == QStringLiteral("Hello ZINC today"));
    CHECK(host->stored().contains(QStringLiteral("Hello ZINC today")));

    // 4. editable: false -> read-only
    Origin readOnlyOrigin = origin2;
    readOnlyOrigin.selection->editable = false;
    const auto ro = callReplace(readOnlyOrigin, {{QStringLiteral("text"), QStringLiteral("No")}});
    CHECK(codeOf(ro) == QStringLiteral("read-only"));
    CHECK(reasonOf(ro) == QStringLiteral("read-only"));

    // 5. Deleted block -> stale-target (block-deleted)
    const QString handle1 = listed.result.value(QStringLiteral("blocks")).toArray().at(1).toObject().value(QStringLiteral("handle")).toString();
    const QString blockId1 = host->blockIdAt(1);
    const QString revNow = flushed.result.value(QStringLiteral("revision")).toString();
    const auto del = host->request(QStringLiteral("blocks.delete"),
                                   {{QStringLiteral("pageId"), QStringLiteral("p1")},
                                    {QStringLiteral("handle"), handle1},
                                    {QStringLiteral("expectedRevision"), revNow}});
    REQUIRE(del.ok);
    Origin deletedOrigin;
    deletedOrigin.pageId = QStringLiteral("p1");
    deletedOrigin.blockHandle = handle1;
    deletedOrigin.selection = SelectionContext{blockId1, QStringLiteral("Second"), 0, 6, true};
    const auto staleDel = callReplace(deletedOrigin, {{QStringLiteral("text"), QStringLiteral("Gone")}});
    CHECK(codeOf(staleDel) == QStringLiteral("stale-target"));
    CHECK(reasonOf(staleDel) == QStringLiteral("block-deleted"));
}

TEST_CASE("M5 selection.replace: live MarkdownEditor single QTextCursor undo step and stale-target",
          "[qml][application][live-document][m5]") {
    auto host = makeLiveHost();
    const QString initial = QStringLiteral("Alpha beta gamma\n");
    host->seed(initial);
    host->load(QStringLiteral("m"));
    REQUIRE(host->liveMarkdown() == initial);

    auto callReplace = [&](const Origin& origin, const QJsonObject& params) {
        auto ctx = host->services->context(false);
        ctx.origin = origin;
        QJsonObject req{{QStringLiteral("apiVersion"), 1},
                        {QStringLiteral("id"), QStringLiteral("srm1")},
                        {QStringLiteral("method"), QStringLiteral("selection.replace")},
                        {QStringLiteral("params"), params}};
        return host->dispatcher.dispatch(QJsonDocument(req).toJson(QJsonDocument::Compact), ctx);
    };

    Origin origin;
    origin.pageId = QStringLiteral("p1");
    origin.selection = SelectionContext{QString(), QStringLiteral("beta"), 6, 10, true};

    const auto ok = callReplace(origin, {{QStringLiteral("text"), QStringLiteral("BETA")}});
    checkConforms(host->dispatcher, QStringLiteral("selection.replace"), ok);
    CHECK(ok.result.value(QStringLiteral("durability")).toString() == QStringLiteral("accepted"));
    CHECK(ok.result.value(QStringLiteral("replaced")).toBool() == true);
    CHECK(host->liveMarkdown() == QStringLiteral("Alpha BETA gamma\n"));
    CHECK(host->dirty(QStringLiteral("m")));

    // Stale selection (original "beta" is no longer at [6, 10))
    const auto stale = callReplace(origin, {{QStringLiteral("text"), QStringLiteral("nope")}});
    CHECK(codeOf(stale) == QStringLiteral("stale-target"));
    CHECK(reasonOf(stale) == QStringLiteral("selection-changed"));
    CHECK(host->liveMarkdown() == QStringLiteral("Alpha BETA gamma\n"));

    // Single QTextCursor undo restores initial text; redo reapplies
    auto* area = host->m->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(area);
    QMetaObject::invokeMethod(area, "undo");
    CHECK(host->liveMarkdown() == initial);
    QMetaObject::invokeMethod(area, "redo");
    CHECK(host->liveMarkdown() == QStringLiteral("Alpha BETA gamma\n"));
}

#if defined(ZINC_EXTENSION_HOST_PATH)
TEST_CASE("M5 Extension command: Biwa command calls selection.get and selection.replace to uppercase selection in live BlockEditor",
          "[qml][script-api][extension-commands][m5]") {
    ScopedEnv env;
    env.set("ZINC_EXTENSION_HOST", ZINC_EXTENSION_HOST_PATH);
    ScriptProviderGuard providerGuard;

    QTemporaryDir pkgRoot;
    REQUIRE(pkgRoot.isValid());
    const QDir dir(pkgRoot.path());
    REQUIRE(dir.mkpath(QStringLiteral("sel-pkg")));
    {
        QFile mf(dir.filePath(QStringLiteral("sel-pkg/manifest.json")));
        REQUIRE(mf.open(QIODevice::WriteOnly));
        mf.write(R"({
            "id": "org.example.m5-sel",
            "version": "1.0.0",
            "apiVersion": 1,
            "name": "M5 Selection",
            "entry": "main.scm",
            "commands": [
                {"id": "upcase-sel", "title": "Upcase Selection", "capabilities": ["context.read", "document.write"]}
            ]
        })");
    }
    {
        QFile sc(dir.filePath(QStringLiteral("sel-pkg/main.scm")));
        REQUIRE(sc.open(QIODevice::WriteOnly));
        sc.write(
            "(define-command \"upcase-sel\" (lambda ()\n"
            "  (let* ((sel (zinc-call \"selection.get\" '()))\n"
            "         (txt (cdr (assoc \"text\" sel)))\n"
            "         (up (string-upcase txt))\n"
            "         (res (zinc-call \"selection.replace\" (list (cons \"text\" up)))))\n"
            "    (message (string-append \"replaced:\" (if (cdr (assoc \"replaced\" res)) \"ok\" \"no\"))))))\n");
    }

    zinc::ui::ExtensionRegistry registry(pkgRoot.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    registerTypesOnce();
    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("testRegistry"), &registry);
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 700; height: 700; visible: true\n"
        "    property alias editor: ed\n"
        "    BlockEditor { id: ed; anchors.fill: parent; extensionRegistry: testRegistry }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/M5SelCmdHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* editor = host->property("editor").value<QObject*>();
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->resetDatabase());
    store->applyPageUpdates({
        QVariantMap{{QStringLiteral("pageId"), QStringLiteral("p1")},
                    {QStringLiteral("title"), QStringLiteral("Selection Page")},
                    {QStringLiteral("parentId"), QString()},
                    {QStringLiteral("depth"), 0},
                    {QStringLiteral("sortOrder"), 0},
                    {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:00")},
                    {QStringLiteral("contentMarkdown"), QStringLiteral("hello world here")}},
    });
    auto services = std::make_unique<zinc::ui::DataStoreServices>(*store, &zinc::ui::LiveDocumentRegistry::instance());
    zinc::ui::ScriptApi::setContextProvider([&services] { return services->context(false); });
    qobject_cast<QQuickWindow*>(host.get())->show();

    QMetaObject::invokeMethod(editor, "loadPage", Q_ARG(QVariant, QStringLiteral("p1")));
    auto* model = editor->property("blocksModel").value<QObject*>();
    REQUIRE(waitUntil([&] { return model->property("count").toInt() == 1; }, 5000));

    auto* controller = host->findChild<zinc::ui::ExtensionCommandController*>();
    auto* notice = host->findChild<QObject*>(QStringLiteral("extensionCommandNotice"));
    REQUIRE(controller);
    REQUIRE(notice);

    int initialUndo = -1;
    QMetaObject::invokeMethod(model, "undoIndex", Q_RETURN_ARG(int, initialUndo));

    const QString blockId = evalIn(editor, QStringLiteral("blocksModel.get(0).blockId")).toString();
    const QVariantMap target{{QStringLiteral("pageId"), QStringLiteral("p1")},
                             {QStringLiteral("anchorId"), blockId},
                             {QStringLiteral("text"), QStringLiteral("world")},
                             {QStringLiteral("start"), 6},
                             {QStringLiteral("end"), 11},
                             {QStringLiteral("editable"), true},
                             {QStringLiteral("generation"), 1}};

    QVariant started;
    REQUIRE(QMetaObject::invokeMethod(editor, "runExtensionCommand", Q_RETURN_ARG(QVariant, started),
                                      Q_ARG(QVariant, QStringLiteral("org.example.m5-sel")),
                                      Q_ARG(QVariant, QStringLiteral("upcase-sel")),
                                      Q_ARG(QVariant, target)));
    REQUIRE(started.toBool());
    REQUIRE(waitUntil([&] { return !controller->property("busy").toBool(); }, 15000));
    INFO("notice: " << notice->property("kind").toString().toStdString()
                    << " | " << notice->property("message").toString().toStdString());
    CHECK(notice->property("kind").toString() == QStringLiteral("message"));
    CHECK(notice->property("message").toString() == QStringLiteral("replaced:ok"));

    CHECK(evalIn(editor, QStringLiteral("blocksModel.get(0).content")).toString() == QStringLiteral("hello WORLD here"));
    int afterUndo = -1;
    QMetaObject::invokeMethod(model, "undoIndex", Q_RETURN_ARG(int, afterUndo));
    CHECK(afterUndo == initialUndo + 1);

    // Single undo reverts it
    QMetaObject::invokeMethod(model, "undo");
    CHECK(evalIn(editor, QStringLiteral("blocksModel.get(0).content")).toString() == QStringLiteral("hello world here"));
}
#endif

// ===================================================================================================
// Milestone 5 Slice 4: Journal, Templates, and Page History
// ===================================================================================================

TEST_CASE("M5 Slice 4: journal.daily and journal.ensureDaily", "[qml][application][m5]") {
    HeadlessFixture f;

    // Non-existent date returns exists: false, pageId: null, and the configured pattern.
    const auto before = f.call(QStringLiteral("journal.daily"), {{QStringLiteral("date"), QStringLiteral("2026-05-14")}});
    checkConforms(f.dispatcher, QStringLiteral("journal.daily"), before);
    CHECK(before.result.value(QStringLiteral("date")).toString() == QStringLiteral("2026-05-14"));
    CHECK(before.result.value(QStringLiteral("exists")).toBool() == false);
    CHECK(before.result.value(QStringLiteral("pageId")).isNull());
    CHECK_FALSE(before.result.value(QStringLiteral("pattern")).toString().isEmpty());

    // Invalid date formats are rejected with invalid-arguments.
    for (const auto& badDate : {QStringLiteral("not-a-date"), QStringLiteral("2026-02-30"),
                                QStringLiteral("2026-5-14"), QStringLiteral("2026-05-14T10:00:00"),
                                QStringLiteral("   ")}) {
        CHECK(codeOf(f.call(QStringLiteral("journal.daily"), {{QStringLiteral("date"), badDate}})) == QStringLiteral("invalid-arguments"));
        CHECK(codeOf(f.call(QStringLiteral("journal.ensureDaily"), {{QStringLiteral("date"), badDate}})) == QStringLiteral("invalid-arguments"));
    }

    // First ensureDaily creates the daily page.
    const auto created = f.call(QStringLiteral("journal.ensureDaily"), {{QStringLiteral("date"), QStringLiteral("2026-05-14")}});
    checkConforms(f.dispatcher, QStringLiteral("journal.ensureDaily"), created);
    CHECK(created.result.value(QStringLiteral("date")).toString() == QStringLiteral("2026-05-14"));
    CHECK(created.result.value(QStringLiteral("created")).toBool() == true);
    CHECK(created.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    const QString dailyId = created.result.value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(dailyId.isEmpty());

    // Second ensureDaily is idempotent and reports created: false with the same pageId.
    const auto existing = f.call(QStringLiteral("journal.ensureDaily"), {{QStringLiteral("date"), QStringLiteral("2026-05-14")}});
    checkConforms(f.dispatcher, QStringLiteral("journal.ensureDaily"), existing);
    CHECK(existing.result.value(QStringLiteral("created")).toBool() == false);
    CHECK(existing.result.value(QStringLiteral("pageId")).toString() == dailyId);

    // journal.daily now reports exists: true with the created pageId.
    const auto after = f.call(QStringLiteral("journal.daily"), {{QStringLiteral("date"), QStringLiteral("2026-05-14")}});
    checkConforms(f.dispatcher, QStringLiteral("journal.daily"), after);
    CHECK(after.result.value(QStringLiteral("exists")).toBool() == true);
    CHECK(after.result.value(QStringLiteral("pageId")).toString() == dailyId);

    // Capability enforcement: workspace.read cannot call journal.ensureDaily.
    auto readOnly = f.ctx();
    readOnly.capabilities = {capability::kWorkspaceRead};
    CHECK(f.call(QStringLiteral("journal.daily"), {{QStringLiteral("date"), QStringLiteral("2026-05-14")}}, &readOnly).ok);
    CHECK(codeOf(f.call(QStringLiteral("journal.ensureDaily"), {{QStringLiteral("date"), QStringLiteral("2026-05-15")}}, &readOnly))
          == QStringLiteral("permission-denied"));
}

TEST_CASE("M5 Slice 4: templates.list and pages.createFromTemplate", "[qml][application][m5]") {
    HeadlessFixture f;
    const QString templatesNbId = QStringLiteral("00000000-0000-0000-0000-000000000002");

    // Initially empty: built-in Template Variables reference page is excluded.
    const auto initialList = f.call(QStringLiteral("templates.list"));
    checkConforms(f.dispatcher, QStringLiteral("templates.list"), initialList);
    CHECK(initialList.result.value(QStringLiteral("total")).toInt() == 0);
    CHECK(initialList.result.value(QStringLiteral("templates")).toArray().isEmpty());
    CHECK(initialList.result.value(QStringLiteral("hasMore")).toBool() == false);

    // Create two template pages in the Templates notebook.
    const auto tmpl1Res = f.call(QStringLiteral("pages.create"),
                                 {{QStringLiteral("title"), QStringLiteral("Meeting Notes")},
                                  {QStringLiteral("notebookId"), templatesNbId}});
    REQUIRE(tmpl1Res.ok);
    const QString tmpl1Id = tmpl1Res.result.value(QStringLiteral("pageId")).toString();
    REQUIRE(f.store.savePageContentMarkdown(tmpl1Id, QStringLiteral("# %title\n\nAgenda items here.")));

    const auto tmpl2Res = f.call(QStringLiteral("pages.create"),
                                 {{QStringLiteral("title"), QStringLiteral("Weekly Review")},
                                  {QStringLiteral("notebookId"), templatesNbId}});
    REQUIRE(tmpl2Res.ok);
    const QString tmpl2Id = tmpl2Res.result.value(QStringLiteral("pageId")).toString();

    // templates.list returns both user templates and still excludes built-in reference page.
    const auto listed = f.call(QStringLiteral("templates.list"), {{QStringLiteral("limit"), 1}, {QStringLiteral("offset"), 0}});
    checkConforms(f.dispatcher, QStringLiteral("templates.list"), listed);
    CHECK(listed.result.value(QStringLiteral("total")).toInt() == 2);
    CHECK(listed.result.value(QStringLiteral("templates")).toArray().size() == 1);
    CHECK(listed.result.value(QStringLiteral("hasMore")).toBool() == true);

    const auto listedAll = f.call(QStringLiteral("templates.list"));
    checkConforms(f.dispatcher, QStringLiteral("templates.list"), listedAll);
    REQUIRE(listedAll.result.value(QStringLiteral("templates")).toArray().size() == 2);
    for (const auto& entry : listedAll.result.value(QStringLiteral("templates")).toArray()) {
        CHECK(entry.toObject().value(QStringLiteral("kind")).toString() != QStringLiteral("built-in"));
        CHECK(entry.toObject().value(QStringLiteral("pageId")).toString() != QStringLiteral("default-template-variables"));
    }

    // Create page from template with expandMacros: true.
    const auto fromTmpl = f.call(QStringLiteral("pages.createFromTemplate"),
                                 {{QStringLiteral("templatePageId"), tmpl1Id},
                                  {QStringLiteral("title"), QStringLiteral("Q2 Sync")},
                                  {QStringLiteral("expandMacros"), true}});
    checkConforms(f.dispatcher, QStringLiteral("pages.createFromTemplate"), fromTmpl);
    CHECK(fromTmpl.result.value(QStringLiteral("durability")).toString() == QStringLiteral("persisted"));
    const QString createdId = fromTmpl.result.value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(createdId.isEmpty());

    const auto createdPage = f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), createdId}});
    REQUIRE(createdPage.ok);
    CHECK(createdPage.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("title")).toString() == QStringLiteral("Q2 Sync"));
    CHECK(createdPage.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("notebookId")).toString()
          == QStringLiteral("00000000-0000-0000-0000-000000000001"));
    CHECK(createdPage.result.value(QStringLiteral("markdown")).toString() == QStringLiteral("# Q2 Sync\n\nAgenda items here."));

    // With expandMacros: false (default), %title stays literal.
    const auto noExpand = f.call(QStringLiteral("pages.createFromTemplate"),
                                 {{QStringLiteral("templatePageId"), tmpl1Id},
                                  {QStringLiteral("title"), QStringLiteral("Raw Copy")},
                                  {QStringLiteral("loose"), true}});
    checkConforms(f.dispatcher, QStringLiteral("pages.createFromTemplate"), noExpand);
    const QString looseId = noExpand.result.value(QStringLiteral("pageId")).toString();
    const auto loosePage = f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), looseId}});
    REQUIRE(loosePage.ok);
    CHECK(loosePage.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("notebookId")).isNull());
    CHECK(loosePage.result.value(QStringLiteral("markdown")).toString() == QStringLiteral("# %title\n\nAgenda items here."));

    // Create under a parent page.
    const auto underParent = f.call(QStringLiteral("pages.createFromTemplate"),
                                    {{QStringLiteral("templatePageId"), tmpl2Id},
                                     {QStringLiteral("parentPageId"), createdId}});
    checkConforms(f.dispatcher, QStringLiteral("pages.createFromTemplate"), underParent);
    const auto childPage = f.call(QStringLiteral("pages.get"),
                                  {{QStringLiteral("pageId"), underParent.result.value(QStringLiteral("pageId")).toString()}});
    REQUIRE(childPage.ok);
    CHECK(childPage.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("parentId")).toString() == createdId);
    CHECK(childPage.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("depth")).toInt() == 1);

    // Error cases: not-found, read-only, conflicting destinations.
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"), {{QStringLiteral("templatePageId"), QStringLiteral("no-such-template")}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"),
                        {{QStringLiteral("templatePageId"), tmpl1Id}, {QStringLiteral("notebookId"), QStringLiteral("no-such-nb")}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"),
                        {{QStringLiteral("templatePageId"), tmpl1Id}, {QStringLiteral("parentPageId"), QStringLiteral("no-such-parent")}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"),
                        {{QStringLiteral("templatePageId"), tmpl1Id}, {QStringLiteral("parentPageId"), QStringLiteral("default-template-variables")}}))
          == QStringLiteral("read-only"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"),
                        {{QStringLiteral("templatePageId"), tmpl1Id},
                         {QStringLiteral("parentPageId"), createdId},
                         {QStringLiteral("notebookId"), templatesNbId}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"),
                        {{QStringLiteral("templatePageId"), tmpl1Id},
                         {QStringLiteral("parentPageId"), createdId},
                         {QStringLiteral("loose"), true}}))
          == QStringLiteral("invalid-arguments"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"),
                        {{QStringLiteral("templatePageId"), tmpl1Id},
                         {QStringLiteral("notebookId"), templatesNbId},
                         {QStringLiteral("loose"), true}}))
          == QStringLiteral("invalid-arguments"));

    // File page cannot be used as a template.
    const QString filePageId = f.createFilePage(QStringLiteral("ext.md"), QStringLiteral("# External\n"));
    CHECK(codeOf(f.call(QStringLiteral("pages.createFromTemplate"), {{QStringLiteral("templatePageId"), filePageId}}))
          == QStringLiteral("read-only"));
}

TEST_CASE("M5 Slice 4: pages.history.list and pages.history.get", "[qml][application][m5]") {
    HeadlessFixture f;

    // Create a page, enable page history, and make edits via pages.setMarkdown so history entries are recorded.
    const auto created = f.call(QStringLiteral("pages.create"), {{QStringLiteral("title"), QStringLiteral("Versioned")}});
    REQUIRE(created.ok);
    const QString pageId = created.result.value(QStringLiteral("pageId")).toString();
    f.store.setPageHistoryDays(pageId, 30);

    const auto initial = f.call(QStringLiteral("pages.get"), {{QStringLiteral("pageId"), pageId}});
    REQUIRE(initial.ok);
    const QString rev0 = initial.result.value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();

    const auto edit1 = f.call(QStringLiteral("pages.setMarkdown"),
                              {{QStringLiteral("pageId"), pageId},
                               {QStringLiteral("expectedRevision"), rev0},
                               {QStringLiteral("markdown"), QStringLiteral("Version one content")}});
    REQUIRE(edit1.ok);
    REQUIRE(f.store.capturePageHistory());
    const QString rev1 = edit1.result.value(QStringLiteral("revision")).toString();

    const auto edit2 = f.call(QStringLiteral("pages.setMarkdown"),
                              {{QStringLiteral("pageId"), pageId},
                               {QStringLiteral("expectedRevision"), rev1},
                               {QStringLiteral("markdown"), QStringLiteral("Version two content")}});
    REQUIRE(edit2.ok);
    REQUIRE(f.store.capturePageHistory());

    // List history entries.
    const auto listed = f.call(QStringLiteral("pages.history.list"), {{QStringLiteral("pageId"), pageId}});
    checkConforms(f.dispatcher, QStringLiteral("pages.history.list"), listed);
    CHECK(listed.result.value(QStringLiteral("pageId")).toString() == pageId);
    const auto entries = listed.result.value(QStringLiteral("entries")).toArray();
    REQUIRE(entries.size() >= 1);
    CHECK(listed.result.value(QStringLiteral("total")).toInt() == entries.size());

    // Fetch the latest snapshot (index 0) and verify exact markdown / previousMarkdown.
    const qint64 latestId = entries.at(0).toObject().value(QStringLiteral("id")).toInteger();
    const auto got = f.call(QStringLiteral("pages.history.get"),
                            {{QStringLiteral("pageId"), pageId}, {QStringLiteral("entryId"), latestId}});
    checkConforms(f.dispatcher, QStringLiteral("pages.history.get"), got);
    CHECK(got.result.value(QStringLiteral("pageId")).toString() == pageId);
    const auto entry = got.result.value(QStringLiteral("entry")).toObject();
    CHECK(entry.value(QStringLiteral("id")).toInteger() == latestId);
    CHECK(entry.value(QStringLiteral("title")).toString() == QStringLiteral("Versioned"));
    CHECK(entry.value(QStringLiteral("markdown")).toString() == QStringLiteral("Version two content"));
    CHECK(entry.value(QStringLiteral("previousTitle")).toString() == QStringLiteral("Versioned"));
    CHECK(entry.value(QStringLiteral("previousMarkdown")).toString() == QStringLiteral(""));

    // Pagination check when multiple entries exist (e.g. latest + baseline).
    if (entries.size() >= 2) {
        const auto page1 = f.call(QStringLiteral("pages.history.list"),
                                  {{QStringLiteral("pageId"), pageId}, {QStringLiteral("limit"), 1}, {QStringLiteral("offset"), 0}});
        checkConforms(f.dispatcher, QStringLiteral("pages.history.list"), page1);
        CHECK(page1.result.value(QStringLiteral("entries")).toArray().size() == 1);
        CHECK(page1.result.value(QStringLiteral("hasMore")).toBool() == true);
    }

    // Error cases: unknown page or unknown entryId.
    CHECK(codeOf(f.call(QStringLiteral("pages.history.list"), {{QStringLiteral("pageId"), QStringLiteral("missing-page")}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.history.get"),
                        {{QStringLiteral("pageId"), QStringLiteral("missing-page")}, {QStringLiteral("entryId"), 1}}))
          == QStringLiteral("not-found"));
    CHECK(codeOf(f.call(QStringLiteral("pages.history.get"),
                        {{QStringLiteral("pageId"), pageId}, {QStringLiteral("entryId"), 999999}}))
          == QStringLiteral("not-found"));

    // Capability enforcement: requires document.read.
    auto wsOnly = f.ctx();
    wsOnly.capabilities = {capability::kWorkspaceRead};
    CHECK(codeOf(f.call(QStringLiteral("pages.history.list"), {{QStringLiteral("pageId"), pageId}}, &wsOnly))
          == QStringLiteral("permission-denied"));
    CHECK(codeOf(f.call(QStringLiteral("pages.history.get"),
                        {{QStringLiteral("pageId"), pageId}, {QStringLiteral("entryId"), latestId}}, &wsOnly))
          == QStringLiteral("permission-denied"));
}
