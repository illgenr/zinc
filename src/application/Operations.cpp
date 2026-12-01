#include "application/Operations.hpp"

#include <QHash>
#include <QJsonArray>
#include <QUuid>
#include <QSet>
#include <QStringList>
#include <algorithm>

#include "application/BlockHandle.hpp"
#include "application/DocumentTransform.hpp"
#include "application/Limits.hpp"
#include "application/Revision.hpp"

namespace zinc::application {

namespace {

// ---- shared guards ----------------------------------------------------------------------------

template <typename T>
ApiResult<T> permissionDenied(const QString& capabilityName) {
    return fail<T>(ErrorCode::PermissionDenied,
                   QStringLiteral("The caller does not have the '%1' capability").arg(capabilityName),
                   QJsonObject{{QStringLiteral("capability"), capabilityName}});
}

ApiError workspaceUnavailable(const ExecutionContext& ctx) {
    auto message = ctx.services.unavailableMessage;
    if (message.isEmpty()) {
        message = QStringLiteral("No workspace is open. Open a workspace in Zinc or use --db for compatibility storage.");
    }
    return makeError(ErrorCode::WorkspaceUnavailable, message,
                     QJsonObject{{QStringLiteral("reason"), ctx.services.unavailableReason}});
}

template <typename T>
struct Guard {
    std::optional<ApiResult<T>> failure;
    WorkspaceStore* store = nullptr;
};

template <typename T>
Guard<T> guard(const ExecutionContext& ctx, const QString& capabilityName) {
    Guard<T> g;
    if (!ctx.capabilities.contains(capabilityName)) {
        g.failure = permissionDenied<T>(capabilityName);
        return g;
    }
    if (ctx.cancellation.isCancelled()) {
        g.failure = fail<T>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
        return g;
    }
    if (!ctx.services.workspace) {
        g.failure = ApiResult<T>::err(workspaceUnavailable(ctx));
        return g;
    }
    g.store = ctx.services.workspace;
    return g;
}

QString trimmed(const QString& s) { return s.trimmed(); }

QString ensureTrailingNewline(QString text) {
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) text += QLatin1Char('\n');
    return text;
}

QJsonValue nullableString(const QString& s) { return s.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(s); }

// ---- tree ---------------------------------------------------------------------------------------

using ChildMap = QHash<QString, QList<PageRow>>;

TreeNode toNode(const PageRow& row) {
    TreeNode node;
    node.pageId = row.pageId;
    node.title = row.title;
    node.icon = row.icon;
    node.readOnly = row.readOnly;
    return node;
}

QList<TreeNode> subtree(const ChildMap& byParent, const QString& parentId, QSet<QString>& path) {
    QList<TreeNode> out;
    for (const auto& child : byParent.value(parentId)) {
        auto node = toNode(child);
        // A repeated node is listed once more and not descended into.
        if (!path.contains(child.pageId)) {
            path.insert(child.pageId);
            node.children = subtree(byParent, child.pageId, path);
            path.remove(child.pageId);
        }
        out.append(std::move(node));
    }
    return out;
}

QList<TreeNode> pagesToTree(const QList<PageRow>& pagesInNotebook) {
    ChildMap byParent;
    QSet<QString> ids;
    for (const auto& page : pagesInNotebook) {
        byParent[page.parentId].append(page);
        ids.insert(page.pageId);
    }
    QList<TreeNode> roots;
    QSet<QString> path;
    for (const auto& page : pagesInNotebook) {
        if (!page.parentId.isEmpty() && ids.contains(page.parentId)) continue;
        auto node = toNode(page);
        path.insert(page.pageId);
        node.children = subtree(byParent, page.pageId, path);
        path.remove(page.pageId);
        roots.append(std::move(node));
    }
    return roots;
}

QJsonObject nodeToJson(const TreeNode& node) {
    QJsonArray children;
    for (const auto& child : node.children) children.append(nodeToJson(child));
    return QJsonObject{{QStringLiteral("pageId"), node.pageId},
                       {QStringLiteral("title"), node.title},
                       {QStringLiteral("icon"), nullableString(node.icon)},
                       {QStringLiteral("readOnly"), node.readOnly},
                       {QStringLiteral("children"), children}};
}

QJsonArray nodesToJson(const QList<TreeNode>& nodes) {
    QJsonArray out;
    for (const auto& n : nodes) out.append(nodeToJson(n));
    return out;
}

QJsonObject treeToJson(const TreeResult& tree) {
    QJsonArray notebooks;
    for (const auto& nb : tree.notebooks) {
        notebooks.append(QJsonObject{{QStringLiteral("notebookId"), nb.notebookId},
                                     {QStringLiteral("name"), nb.name},
                                     {QStringLiteral("pages"), nodesToJson(nb.pages)}});
    }
    QJsonObject out{{QStringLiteral("notebooks"), notebooks}};
    out.insert(QStringLiteral("loose"),
               tree.loose ? QJsonValue(QJsonObject{{QStringLiteral("pages"), nodesToJson(*tree.loose)}}) : QJsonValue(QJsonValue::Null));
    return out;
}

std::optional<TreeNode> nodeFromJson(const QJsonValue& value) {
    if (!value.isObject()) return std::nullopt;
    const auto o = value.toObject();
    TreeNode node;
    node.pageId = o.value(QStringLiteral("pageId")).toString();
    node.title = o.value(QStringLiteral("title")).toString();
    node.icon = o.value(QStringLiteral("icon")).toString();
    node.readOnly = o.value(QStringLiteral("readOnly")).toBool();
    for (const auto& child : o.value(QStringLiteral("children")).toArray()) {
        auto c = nodeFromJson(child);
        if (!c) return std::nullopt;
        node.children.append(std::move(*c));
    }
    return node;
}

std::optional<QList<TreeNode>> nodesFromJson(const QJsonValue& value) {
    if (!value.isArray()) return std::nullopt;
    QList<TreeNode> out;
    for (const auto& item : value.toArray()) {
        auto n = nodeFromJson(item);
        if (!n) return std::nullopt;
        out.append(std::move(*n));
    }
    return out;
}

// ---- pages --------------------------------------------------------------------------------------

QJsonObject pageInfoToJson(const PageInfo& info) {
    const auto& r = info.record;
    return QJsonObject{{QStringLiteral("pageId"), r.row.pageId},
                       {QStringLiteral("title"), r.row.title},
                       {QStringLiteral("icon"), nullableString(r.row.icon)},
                       {QStringLiteral("notebookId"), nullableString(r.row.notebookId)},
                       {QStringLiteral("parentId"), nullableString(r.row.parentId)},
                       {QStringLiteral("depth"), r.depth},
                       {QStringLiteral("sortOrder"), r.sortOrder},
                       {QStringLiteral("kind"), pageKindString(r.kind)},
                       {QStringLiteral("readOnly"), r.row.readOnly},
                       {QStringLiteral("revision"), info.revision},
                       {QStringLiteral("createdAt"), nullableString(r.createdAt)},
                       {QStringLiteral("updatedAt"), nullableString(r.updatedAt)}};
}

ApiResult<PageRecord> resolvePage(WorkspaceStore& store, const PageSelector& selector) {
    const auto id = trimmed(selector.pageId);
    const auto name = trimmed(selector.title);
    const bool hasId = !id.isEmpty();
    const bool hasName = !name.isEmpty();
    if (hasId == hasName) {
        return fail<PageRecord>(ErrorCode::InvalidArguments, QStringLiteral("Provide exactly one of --id or --name"));
    }
    const auto byId = [&](const QString& pageId) -> ApiResult<PageRecord> {
        if (auto page = store.page(pageId)) return ApiResult<PageRecord>::ok(*page);
        return fail<PageRecord>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    };
    if (hasId) return byId(id);

    QStringList ids;
    for (const auto& row : store.pages()) {
        if (row.title == name) ids.append(row.pageId);
    }
    if (ids.isEmpty()) {
        return fail<PageRecord>(ErrorCode::NotFound, QStringLiteral("Page not found by name: ") + name,
                                QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("title"), name}});
    }
    if (ids.size() > 1) {
        QJsonArray matches;
        for (const auto& m : ids) matches.append(m);
        return fail<PageRecord>(ErrorCode::InvalidArguments, QStringLiteral("Multiple pages match name: ") + name,
                                QJsonObject{{QStringLiteral("reason"), QStringLiteral("ambiguous")}, {QStringLiteral("matches"), matches}});
    }
    return byId(ids.at(0));
}

ApiResult<DocumentSnapshot> readDocument(const ExecutionContext& ctx, const QString& pageId) {
    if (!ctx.services.documents) {
        return fail<DocumentSnapshot>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Read);
    if (adapter.is_err()) return ApiResult<DocumentSnapshot>::err(adapter.unwrap_err());
    return adapter.unwrap()->read();
}

QJsonObject withDurability(QJsonObject result) {
    result.insert(QStringLiteral("durability"), QStringLiteral("persisted"));
    return result;
}

} // namespace

// ---- public typed operations ---------------------------------------------------------------------

std::optional<ApiError> requireCapability(const ExecutionContext& ctx, const QString& capabilityName) {
    if (capabilityName.isEmpty() || ctx.capabilities.contains(capabilityName)) return std::nullopt;
    return makeError(ErrorCode::PermissionDenied,
                     QStringLiteral("The caller does not have the '%1' capability").arg(capabilityName),
                     QJsonObject{{QStringLiteral("capability"), capabilityName}});
}

TreeResult buildTree(const QList<NotebookRow>& notebooks, const QList<PageRow>& pages, bool includeLoose) {
    TreeResult out;
    for (const auto& nb : notebooks) {
        QList<PageRow> inNotebook;
        for (const auto& page : pages) {
            if (page.notebookId == nb.notebookId) inNotebook.append(page);
        }
        out.notebooks.append(NotebookTree{nb.notebookId, nb.name, pagesToTree(inNotebook)});
    }
    if (includeLoose) {
        QList<PageRow> loose;
        for (const auto& page : pages) {
            if (page.notebookId.isEmpty()) loose.append(page);
        }
        if (!loose.isEmpty()) out.loose = pagesToTree(loose);
    }
    return out;
}

std::optional<TreeResult> treeFromJson(const QJsonObject& result) {
    TreeResult tree;
    if (!result.value(QStringLiteral("notebooks")).isArray()) return std::nullopt;
    for (const auto& item : result.value(QStringLiteral("notebooks")).toArray()) {
        if (!item.isObject()) return std::nullopt;
        const auto o = item.toObject();
        NotebookTree nb;
        nb.notebookId = o.value(QStringLiteral("notebookId")).toString();
        nb.name = o.value(QStringLiteral("name")).toString();
        auto pages = nodesFromJson(o.value(QStringLiteral("pages")));
        if (!pages) return std::nullopt;
        nb.pages = std::move(*pages);
        tree.notebooks.append(std::move(nb));
    }
    const auto loose = result.value(QStringLiteral("loose"));
    if (loose.isObject()) {
        auto pages = nodesFromJson(loose.toObject().value(QStringLiteral("pages")));
        if (!pages) return std::nullopt;
        tree.loose = std::move(*pages);
    }
    return tree;
}

ApiResult<TreeResult> treeGet(const ExecutionContext& ctx, const TreeGetArgs& args) {
    auto g = guard<TreeResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    const auto pages = g.store->pages();
    if (!ctx.unbounded && pages.size() > limits::kMaxTreePages) {
        return fail<TreeResult>(ErrorCode::LimitExceeded, QStringLiteral("The workspace has more pages than one tree.get result allows"),
                                QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxTreePages")},
                                            {QStringLiteral("max"), limits::kMaxTreePages},
                                            {QStringLiteral("actual"), static_cast<qint64>(pages.size())}});
    }
    return ApiResult<TreeResult>::ok(buildTree(g.store->notebooks(), pages, args.includeLoose));
}

ApiResult<PageReadResult> pagesGet(const ExecutionContext& ctx, const PageSelector& selector) {
    auto g = guard<PageReadResult>(ctx, capability::kDocumentRead);
    if (g.failure) return *g.failure;
    const auto record = resolvePage(*g.store, selector);
    if (record.is_err()) return ApiResult<PageReadResult>::err(record.unwrap_err());
    const auto snapshot = readDocument(ctx, record.unwrap().row.pageId);
    if (snapshot.is_err()) return ApiResult<PageReadResult>::err(snapshot.unwrap_err());
    return ApiResult<PageReadResult>::ok(PageReadResult{PageInfo{record.unwrap(), snapshot.unwrap().revision}, snapshot.unwrap().markdown});
}

ApiResult<ExportResult> pagesExport(const ExecutionContext& ctx, const ExportArgs& args) {
    const bool html = args.format == QLatin1String("html");
    if (!html && args.format != QLatin1String("markdown")) {
        return fail<ExportResult>(ErrorCode::InvalidArguments, QStringLiteral("Unknown export format: ") + args.format,
                                  QJsonObject{{QStringLiteral("path"), QStringLiteral("params.format")}});
    }
    auto read = pagesGet(ctx, args.selector);
    if (read.is_err()) return ApiResult<ExportResult>::err(read.unwrap_err());
    const auto value = read.unwrap();
    QString content = value.markdown;
    if (html) {
        if (!ctx.services.markdownToHtml) {
            return fail<ExportResult>(ErrorCode::UnsupportedOperation, QStringLiteral("HTML export is not available in this build"));
        }
        content = ctx.services.markdownToHtml(value.markdown);
    }
    return ApiResult<ExportResult>::ok(ExportResult{value.page.record.row.pageId, args.format, ensureTrailingNewline(content), value.page.revision});
}

ApiResult<QString> notebooksCreate(const ExecutionContext& ctx, const QString& rawName) {
    auto g = guard<QString>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto name = trimmed(rawName);
    if (name.isEmpty()) return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("Notebook name is required"));
    const auto id = g.store->createNotebook(name);
    if (id.isEmpty()) return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Failed to create notebook"), QJsonObject{{QStringLiteral("stage"), QStringLiteral("create")}});
    if (!g.store->notebookExists(id)) {
        return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Notebook creation did not persist"), QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
    }
    return ApiResult<QString>::ok(id);
}

ApiResult<QString> notebooksDelete(const ExecutionContext& ctx, const QString& rawId, bool deletePages) {
    auto g = guard<QString>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto id = trimmed(rawId);
    if (id.isEmpty()) return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("Notebook id is required"));
    if (!g.store->notebookExists(id)) {
        return fail<QString>(ErrorCode::NotFound, QStringLiteral("Notebook not found: ") + id,
                             QJsonObject{{QStringLiteral("kind"), QStringLiteral("notebook")}, {QStringLiteral("id"), id}});
    }
    g.store->deleteNotebook(id, deletePages);
    if (g.store->notebookExists(id)) {
        return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Notebook delete did not persist"), QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
    }
    return ApiResult<QString>::ok(id);
}

ApiResult<QString> pagesCreate(const ExecutionContext& ctx, const CreatePageArgs& args) {
    auto g = guard<QString>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto title = trimmed(args.title);
    if (title.isEmpty()) return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("Page title is required"));

    const auto parentId = trimmed(args.parentPageId);
    const bool hasParent = !parentId.isEmpty();
    const bool hasNotebook = !trimmed(args.notebookId).isEmpty();
    if (hasParent && (hasNotebook || args.loose)) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("Use either --parent OR (--notebook/--loose), not both"));
    }

    NewPageRow row;
    row.title = title;
    if (hasParent) {
        const auto parent = g.store->page(parentId);
        if (!parent) {
            return fail<QString>(ErrorCode::NotFound, QStringLiteral("Parent page not found: ") + parentId,
                                 QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), parentId}});
        }
        row.notebookId = parent->row.notebookId;
        row.parentId = parent->row.pageId;
        row.depth = parent->depth + 1;
        row.includeNotebookId = true;
    } else if (args.loose) {
        row.includeNotebookId = true;
    } else if (hasNotebook) {
        // Legacy behavior kept in version 1: the notebook id is not checked for existence.
        row.notebookId = trimmed(args.notebookId);
        row.includeNotebookId = true;
    }
    row.pageId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    g.store->savePage(row);
    if (!g.store->page(row.pageId)) {
        return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Failed to create page"), QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
    }
    return ApiResult<QString>::ok(row.pageId);
}

ApiResult<QString> pagesDelete(const ExecutionContext& ctx, const QString& rawId) {
    auto g = guard<QString>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto id = trimmed(rawId);
    if (id.isEmpty()) return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"));
    const auto page = g.store->page(id);
    if (!page) {
        return fail<QString>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + id,
                             QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), id}});
    }
    const auto refused = [&](const QString& reason) {
        return fail<QString>(ErrorCode::ReadOnly, QStringLiteral("Page delete did not persist"),
                             QJsonObject{{QStringLiteral("pageId"), id}, {QStringLiteral("reason"), reason}});
    };
    // The store ignores these ids silently; refuse up front with the same message.
    if (page->kind == PageKind::BuiltIn) return refused(QStringLiteral("built-in"));
    if (page->kind == PageKind::File) return refused(QStringLiteral("file-page"));

    g.store->deletePage(id);
    if (g.store->page(id)) {
        if (page->row.readOnly) return refused(page->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : page->readOnlyReason);
        return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Page delete did not persist"), QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
    }
    return ApiResult<QString>::ok(id);
}


ApiResult<InsertBlocksResult> blocksInsert(const ExecutionContext& ctx, const InsertBlocksArgs& args) {
    auto g = guard<InsertBlocksResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (const auto invalid = validateInsertBlocks(args.blocks)) return ApiResult<InsertBlocksResult>::err(*invalid);
    if (!ctx.services.documents) {
        return fail<InsertBlocksResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }

    QString pageId;
    QString handle;
    if (args.targetKind == QLatin1String("origin")) {
        if (!ctx.origin || ctx.origin->blockHandle.isEmpty()) {
            return fail<InsertBlocksResult>(ErrorCode::PermissionDenied, QStringLiteral("This caller has no origin block to insert after"),
                                            QJsonObject{{QStringLiteral("capability"), QStringLiteral("origin")}});
        }
        pageId = ctx.origin->pageId;
        handle = ctx.origin->blockHandle;
        if (!args.pageId.isEmpty() && args.pageId != pageId) {
            return fail<InsertBlocksResult>(ErrorCode::InvalidArguments, QStringLiteral("pageId is not the origin's page"),
                                            QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("origin-page-mismatch")}});
        }
    } else {
        pageId = trimmed(args.pageId);
        handle = args.targetHandle;
        if (pageId.isEmpty()) {
            return fail<InsertBlocksResult>(ErrorCode::InvalidArguments, QStringLiteral("pageId is required with a block target"),
                                            QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("required")}});
        }
    }
    const auto decoded = decodeBlockHandle(handle);
    if (!decoded) {
        return fail<InsertBlocksResult>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"),
                                        QJsonObject{{QStringLiteral("path"), QStringLiteral("params.target.handle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
    }

    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<InsertBlocksResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<InsertBlocksResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                        QJsonObject{{QStringLiteral("pageId"), pageId},
                                                    {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }

    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write, decoded->registrationId);
    if (adapter.is_err()) return ApiResult<InsertBlocksResult>::err(adapter.unwrap_err());

    EditPlan plan;
    plan.kind = EditPlan::Kind::InsertBlocksAfterOrigin;
    plan.blocks = args.blocks;
    Precondition precondition;
    precondition.expectedRevision = args.expectedRevision;
    precondition.origin = QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("blockHandle"), handle}};
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<InsertBlocksResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<InsertBlocksResult>::err(outcome.unwrap_err());
    return ApiResult<InsertBlocksResult>::ok(InsertBlocksResult{pageId, outcome.unwrap().revision, outcome.unwrap().durability, outcome.unwrap().inserted});
}

// ---- JSON operations -------------------------------------------------------------------------------

namespace {

const char* kDefs = R"JSON(
"$defs":{
 "TreeNode":{"type":"object","additionalProperties":false,"required":["pageId","title","children"],
  "properties":{"pageId":{"type":"string"},"title":{"type":"string"},"icon":{"type":["string","null"]},
   "readOnly":{"type":"boolean"},"children":{"type":"array","items":{"$ref":"#/$defs/TreeNode"}}}},
 "PageInfo":{"type":"object","additionalProperties":false,
  "required":["pageId","title","notebookId","parentId","depth","kind","readOnly","revision","createdAt","updatedAt"],
  "properties":{"pageId":{"type":"string"},"title":{"type":"string"},"icon":{"type":["string","null"]},
   "notebookId":{"type":["string","null"]},"parentId":{"type":["string","null"]},"depth":{"type":"integer","minimum":0},
   "sortOrder":{"type":"integer"},"kind":{"enum":["note","built-in","file"]},"readOnly":{"type":"boolean"},
   "revision":{"type":"string"},"createdAt":{"type":["string","null"]},"updatedAt":{"type":["string","null"]}}},
 "Block":{"oneOf":[
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"paragraph"},"text":{"type":"string"}}},
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"code"},"text":{"type":"string"},
    "language":{"type":"string","maxLength":64,"pattern":"^[A-Za-z0-9_+#.-]*$"}}}]}
})JSON";

QJsonObject schemaWithDefs(const QString& body) {
    return parseSchema((QStringLiteral("{") + body + QStringLiteral(",") + QString::fromLatin1(kDefs) + QStringLiteral("}")).toUtf8().constData());
}

const QString kSelectorProps = QStringLiteral(
    "\"pageId\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":128},\"title\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":1024}");

PageSelector selectorFrom(const QJsonObject& p) {
    return PageSelector{p.value(QStringLiteral("pageId")).toString(), p.value(QStringLiteral("title")).toString()};
}

// pages.get/export: any selector problem keeps the historical message.
std::optional<QString> selectorMessage(const SchemaViolation& v) {
    if (v.keyword == QLatin1String("oneOf") || v.keyword == QLatin1String("minLength") || v.keyword == QLatin1String("required")) {
        return QStringLiteral("Provide exactly one of --id or --name");
    }
    return std::nullopt;
}

std::function<std::optional<QString>(const SchemaViolation&)> messageFor(const QString& keywordList, const QString& message) {
    const auto keywords = keywordList.split(QLatin1Char(','));
    return [keywords, message](const SchemaViolation& v) -> std::optional<QString> {
        return keywords.contains(v.keyword) ? std::optional<QString>(message) : std::nullopt;
    };
}

ApiResult<QJsonObject> describeHandler(const ExecutionContext& ctx, const QJsonObject& params) {
    if (!ctx.registry) return fail<QJsonObject>(ErrorCode::InternalError, QStringLiteral("No registry"));
    const auto describeOne = [&](const OperationDescriptor& op) {
        QString reason;
        if (!op.capability.isEmpty() && !ctx.capabilities.contains(op.capability)) reason = QStringLiteral("missing-capability");
        else if (op.requiresWorkspace && !ctx.services.workspace) reason = QStringLiteral("no-workspace");
        else if (op.requiresUi && !ctx.services.hasUi) reason = QStringLiteral("ui-required");
        else if (op.requiresOrigin && !ctx.origin) reason = QStringLiteral("origin-required");
        return QJsonObject{{QStringLiteral("name"), op.name},
                           {QStringLiteral("since"), op.since},
                           {QStringLiteral("summary"), op.summary},
                           {QStringLiteral("capability"), nullableString(op.capability)},
                           {QStringLiteral("mutates"), op.mutates},
                           {QStringLiteral("requiresUi"), op.requiresUi},
                           {QStringLiteral("requiresOrigin"), op.requiresOrigin},
                           {QStringLiteral("available"), reason.isEmpty()},
                           {QStringLiteral("unavailableReason"), nullableString(reason)},
                           {QStringLiteral("params"), op.params},
                           {QStringLiteral("result"), op.result}};
    };
    QJsonArray operations;
    if (params.contains(QStringLiteral("operation"))) {
        const auto name = params.value(QStringLiteral("operation")).toString();
        const auto* op = ctx.registry->find(name);
        if (!op) {
            return fail<QJsonObject>(ErrorCode::UnsupportedOperation, QStringLiteral("Unknown operation: ") + name,
                                     QJsonObject{{QStringLiteral("method"), name}});
        }
        operations.append(describeOne(*op));
    } else {
        for (const auto& op : ctx.registry->all()) operations.append(describeOne(op));
    }
    QStringList caps(ctx.capabilities.begin(), ctx.capabilities.end());
    std::sort(caps.begin(), caps.end());
    QJsonArray capsJson;
    for (const auto& c : caps) capsJson.append(c);
    return ApiResult<QJsonObject>::ok(QJsonObject{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("supportedVersions"), QJsonArray{1}},
        {QStringLiteral("application"), QJsonObject{{QStringLiteral("name"), QStringLiteral("Zinc")},
                                                    {QStringLiteral("version"), ctx.services.applicationVersion}}},
        {QStringLiteral("workspace"), ctx.services.workspace ? QJsonValue(ctx.services.workspace->token()) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("mode"), ctx.services.mode},
        {QStringLiteral("capabilities"), capsJson},
        {QStringLiteral("limits"), limits::toJson()},
        {QStringLiteral("operations"), operations}});
}

} // namespace

OperationRegistry makeStandardRegistry() {
    OperationRegistry registry;

    {
        OperationDescriptor op;
        op.name = QStringLiteral("api.describe");
        op.summary = QStringLiteral("Describe this server: versions, limits, granted capabilities and operations.");
        op.requiresWorkspace = false;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"properties":{"operation":{"type":"string","minLength":1,"maxLength":128}}})JSON");
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,
"required":["apiVersion","supportedVersions","application","workspace","capabilities","limits","operations"],
"properties":{"apiVersion":{"const":1},"supportedVersions":{"type":"array","items":{"type":"integer"}},
 "application":{"type":"object","required":["name","version"],"properties":{"name":{"const":"Zinc"},"version":{"type":"string"}}},
 "workspace":{"type":["string","null"]},"mode":{"enum":["headless","live"]},
 "capabilities":{"type":"array","items":{"type":"string"}},"limits":{"type":"object"},
 "operations":{"type":"array","items":{"type":"object"}}})JSON"));
        op.handler = describeHandler;
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("tree.get");
        op.summary = QStringLiteral("Read the notebook and page tree.");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"properties":{"includeLoose":{"type":"boolean"}}})JSON");
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["notebooks","loose"],
"properties":{"notebooks":{"type":"array","items":{"type":"object","additionalProperties":false,
  "required":["notebookId","name","pages"],"properties":{"notebookId":{"type":"string"},"name":{"type":"string"},
  "pages":{"type":"array","items":{"$ref":"#/$defs/TreeNode"}}}}},
 "loose":{"type":["object","null"],"properties":{"pages":{"type":"array","items":{"$ref":"#/$defs/TreeNode"}}}}})JSON"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto tree = treeGet(ctx, TreeGetArgs{p.value(QStringLiteral("includeLoose")).toBool(true)});
            if (tree.is_err()) return ApiResult<QJsonObject>::err(tree.unwrap_err());
            return ApiResult<QJsonObject>::ok(treeToJson(tree.unwrap()));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.get");
        op.summary = QStringLiteral("Read a page's metadata and current Markdown.");
        op.capability = capability::kDocumentRead;
        op.params = parseSchema(("{\"type\":\"object\",\"additionalProperties\":false,\"oneOf\":[{\"required\":[\"pageId\"]},{\"required\":[\"title\"]}],\"properties\":{" + kSelectorProps + "}}").toUtf8().constData());
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["page","markdown"],
"properties":{"page":{"$ref":"#/$defs/PageInfo"},"markdown":{"type":"string"}})JSON"));
        op.rewriteViolation = selectorMessage;
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = pagesGet(ctx, selectorFrom(p));
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("page"), pageInfoToJson(r.unwrap().page)},
                                                          {QStringLiteral("markdown"), r.unwrap().markdown}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.export");
        op.summary = QStringLiteral("Export a page as Markdown or HTML, exactly as `zinc note` prints it.");
        op.capability = capability::kDocumentRead;
        op.params = parseSchema(("{\"type\":\"object\",\"additionalProperties\":false,\"oneOf\":[{\"required\":[\"pageId\"]},{\"required\":[\"title\"]}],\"properties\":{" + kSelectorProps + ",\"format\":{\"enum\":[\"markdown\",\"html\"]}}}").toUtf8().constData());
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","format","content","revision"],
"properties":{"pageId":{"type":"string"},"format":{"enum":["markdown","html"]},"content":{"type":"string"},"revision":{"type":"string"}}})JSON");
        op.rewriteViolation = [](const SchemaViolation& v) -> std::optional<QString> {
            if (v.path == QLatin1String("params.format")) return std::nullopt;
            return selectorMessage(v);
        };
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = pagesExport(ctx, ExportArgs{selectorFrom(p), p.value(QStringLiteral("format")).toString(QStringLiteral("markdown"))});
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), v.pageId}, {QStringLiteral("format"), v.format},
                                                          {QStringLiteral("content"), v.content}, {QStringLiteral("revision"), v.revision}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("notebooks.create");
        op.summary = QStringLiteral("Create a notebook.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["name"],"properties":{"name":{"type":"string","minLength":1,"maxLength":1024}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["notebookId","durability"],
"properties":{"notebookId":{"type":"string"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.rewriteViolation = messageFor(QStringLiteral("minLength,required"), QStringLiteral("Notebook name is required"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = notebooksCreate(ctx, p.value(QStringLiteral("name")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("notebookId"), r.unwrap()}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("notebooks.delete");
        op.summary = QStringLiteral("Delete a notebook; its pages become loose or go to Trash.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["notebookId"],
"properties":{"notebookId":{"type":"string","minLength":1,"maxLength":128},"deletePages":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["notebookId","deleted","durability"],
"properties":{"notebookId":{"type":"string"},"deleted":{"const":true},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.rewriteViolation = messageFor(QStringLiteral("minLength,required"), QStringLiteral("Notebook id is required"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = notebooksDelete(ctx, p.value(QStringLiteral("notebookId")).toString(), p.value(QStringLiteral("deletePages")).toBool(false));
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("notebookId"), r.unwrap()}, {QStringLiteral("deleted"), true}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.create");
        op.summary = QStringLiteral("Create an empty page in a notebook, as a loose note or under a parent page.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["title"],
"properties":{"title":{"type":"string","minLength":1,"maxLength":1024},"notebookId":{"type":"string","maxLength":128},
"parentPageId":{"type":"string","maxLength":128},"loose":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","durability"],
"properties":{"pageId":{"type":"string"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.rewriteViolation = messageFor(QStringLiteral("minLength,required"), QStringLiteral("Page title is required"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = pagesCreate(ctx, CreatePageArgs{p.value(QStringLiteral("title")).toString(), p.value(QStringLiteral("notebookId")).toString(),
                                                           p.value(QStringLiteral("loose")).toBool(false), p.value(QStringLiteral("parentPageId")).toString()});
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("pageId"), r.unwrap()}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.delete");
        op.summary = QStringLiteral("Move a page and its descendants to Trash.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId"],"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","deleted","durability"],
"properties":{"pageId":{"type":"string"},"deleted":{"const":true},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.rewriteViolation = messageFor(QStringLiteral("minLength,required"), QStringLiteral("Page id is required"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = pagesDelete(ctx, p.value(QStringLiteral("pageId")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("pageId"), r.unwrap()}, {QStringLiteral("deleted"), true}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("blocks.insert");
        op.summary = QStringLiteral("Insert paragraph or code blocks right after the caller's origin block or after a block handle.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.params = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["position","target","blocks"],
"properties":{
 "pageId":{"type":"string","minLength":1,"maxLength":128},
 "position":{"const":"after"},
 "target":{"oneOf":[
   {"type":"object","additionalProperties":false,"required":["kind"],"properties":{"kind":{"const":"origin"}}},
   {"type":"object","additionalProperties":false,"required":["kind","handle"],
    "properties":{"kind":{"const":"block"},"handle":{"type":"string","minLength":1,"maxLength":128}}}]},
 "expectedRevision":{"type":"string","maxLength":128},
 "flush":{"type":"boolean"},
 "blocks":{"type":"array","minItems":1,"maxItems":64,"items":{"$ref":"#/$defs/Block"}}})JSON"));
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["pageId","revision","durability","inserted"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},"durability":{"enum":["accepted","persisted"]},
 "inserted":{"type":"array","items":{"type":"object","additionalProperties":false,"required":["handle","type"],
  "properties":{"handle":{"type":"string"},"type":{"enum":["paragraph","code"]}}}}})JSON"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            InsertBlocksArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            const auto target = p.value(QStringLiteral("target")).toObject();
            args.targetKind = target.value(QStringLiteral("kind")).toString();
            args.targetHandle = target.value(QStringLiteral("handle")).toString();
            if (p.contains(QStringLiteral("expectedRevision"))) args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            for (const auto& entry : p.value(QStringLiteral("blocks")).toArray()) {
                const auto b = entry.toObject();
                args.blocks.append(BlockSpec{b.value(QStringLiteral("type")).toString(), b.value(QStringLiteral("text")).toString(),
                                             b.value(QStringLiteral("language")).toString()});
            }
            const auto r = blocksInsert(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            QJsonArray inserted;
            for (const auto& b : r.unwrap().inserted) {
                inserted.append(QJsonObject{{QStringLiteral("handle"), b.handle}, {QStringLiteral("type"), b.type}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("revision"), r.unwrap().revision},
                                                          {QStringLiteral("durability"), r.unwrap().durability},
                                                          {QStringLiteral("inserted"), inserted}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("context.get");
        op.summary = QStringLiteral("The caller's own origin: workspace, page, block handle and session generation (cells only).");
        op.capability = capability::kContextRead;
        op.requiresOrigin = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"properties":{}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["workspace","pageId","blockHandle","generation"],
"properties":{"workspace":{"type":"string"},"pageId":{"type":"string"},"blockHandle":{"type":"string"},"generation":{"type":"integer"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject&) {
            if (!ctx.origin) {
                return fail<QJsonObject>(ErrorCode::PermissionDenied, QStringLiteral("This caller has no origin"));
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("workspace"), ctx.services.workspace ? ctx.services.workspace->token() : QString()},
                {QStringLiteral("pageId"), ctx.origin->pageId},
                {QStringLiteral("blockHandle"), ctx.origin->blockHandle},
                {QStringLiteral("generation"), static_cast<double>(ctx.origin->generation)}});
        };
        registry.add(std::move(op));
    }
    return registry;
}

} // namespace zinc::application
