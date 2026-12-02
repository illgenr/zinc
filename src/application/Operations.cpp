#include "application/Operations.hpp"

#include <QDate>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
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

bool hasUnpairedSurrogate(const QString& s) {
    for (qsizetype i = 0; i < s.size(); ++i) {
        const auto c = s.at(i);
        if (c.isHighSurrogate()) {
            if (i + 1 >= s.size() || !s.at(i + 1).isLowSurrogate()) return true;
            ++i;
        } else if (c.isLowSurrogate()) {
            return true;
        }
    }
    return false;
}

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

ApiResult<RenameNotebookResult> notebooksRename(const ExecutionContext& ctx, const QString& rawId, const QString& rawName) {
    auto g = guard<RenameNotebookResult>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto id = trimmed(rawId);
    if (id.isEmpty()) {
        return fail<RenameNotebookResult>(ErrorCode::InvalidArguments, QStringLiteral("Notebook id is required"),
                                          QJsonObject{{QStringLiteral("path"), QStringLiteral("params.notebookId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto name = trimmed(rawName);
    if (name.isEmpty()) {
        return fail<RenameNotebookResult>(ErrorCode::InvalidArguments, QStringLiteral("Notebook name is required"),
                                          QJsonObject{{QStringLiteral("path"), QStringLiteral("params.name")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (!g.store->notebookExists(id)) {
        return fail<RenameNotebookResult>(ErrorCode::NotFound, QStringLiteral("Notebook not found: ") + id,
                                          QJsonObject{{QStringLiteral("kind"), QStringLiteral("notebook")}, {QStringLiteral("id"), id}});
    }
    if (!g.store->renameNotebook(id, name)) {
        return fail<RenameNotebookResult>(ErrorCode::SaveFailed, QStringLiteral("Failed to rename notebook"),
                                          QJsonObject{{QStringLiteral("stage"), QStringLiteral("save")}});
    }
    return ApiResult<RenameNotebookResult>::ok(RenameNotebookResult{id, name});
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

ApiResult<RenamePageResult> pagesRename(const ExecutionContext& ctx, const QString& rawId, const QString& rawTitle) {
    auto g = guard<RenamePageResult>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto id = trimmed(rawId);
    if (id.isEmpty()) {
        return fail<RenamePageResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                      QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto title = trimmed(rawTitle);
    if (title.isEmpty()) {
        return fail<RenamePageResult>(ErrorCode::InvalidArguments, QStringLiteral("Page title is required"),
                                      QJsonObject{{QStringLiteral("path"), QStringLiteral("params.title")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto page = g.store->page(id);
    if (!page) {
        return fail<RenamePageResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + id,
                                      QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), id}});
    }
    if (page->kind != PageKind::Note || page->row.readOnly) {
        const auto reason = page->kind == PageKind::BuiltIn ? QStringLiteral("built-in")
            : page->kind == PageKind::File                  ? QStringLiteral("file-page")
            : !page->readOnlyReason.isEmpty()               ? page->readOnlyReason
                                                            : QStringLiteral("read-only");
        return fail<RenamePageResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                      QJsonObject{{QStringLiteral("pageId"), id}, {QStringLiteral("reason"), reason}});
    }
    if (!g.store->renamePage(id, title)) {
        return fail<RenamePageResult>(ErrorCode::SaveFailed, QStringLiteral("Failed to rename page"),
                                      QJsonObject{{QStringLiteral("stage"), QStringLiteral("save")}});
    }
    return ApiResult<RenamePageResult>::ok(RenamePageResult{id, title});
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

ApiResult<SetMarkdownResult> pagesSetMarkdown(const ExecutionContext& ctx, const SetMarkdownArgs& args) {
    auto g = guard<SetMarkdownResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (!ctx.services.documents) {
        return fail<SetMarkdownResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<SetMarkdownResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (args.expectedRevision.isEmpty()) {
        return fail<SetMarkdownResult>(ErrorCode::InvalidArguments, QStringLiteral("expectedRevision is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.expectedRevision")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<SetMarkdownResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                       QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<SetMarkdownResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                       QJsonObject{{QStringLiteral("pageId"), pageId},
                                                   {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write);
    if (adapter.is_err()) return ApiResult<SetMarkdownResult>::err(adapter.unwrap_err());
    EditPlan plan;
    plan.kind = EditPlan::Kind::ReplaceMarkdown;
    plan.markdown = args.markdown;
    Precondition precondition;
    precondition.expectedRevision = args.expectedRevision;
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<SetMarkdownResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<SetMarkdownResult>::err(outcome.unwrap_err());
    return ApiResult<SetMarkdownResult>::ok(SetMarkdownResult{pageId, outcome.unwrap().revision, outcome.unwrap().durability});
}

ApiResult<OpenPageResult> pagesOpen(const ExecutionContext& ctx, const OpenPageArgs& args) {
    auto g = guard<OpenPageResult>(ctx, capability::kUiNavigate);
    if (g.failure) return *g.failure;
    if (!ctx.services.hasUi || !ctx.services.openPage) {
        return fail<OpenPageResult>(ErrorCode::UiRequired, QStringLiteral("This operation needs a running Zinc window"));
    }
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<OpenPageResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                    QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (!g.store->page(pageId)) {
        return fail<OpenPageResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                    QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    const auto opened = ctx.services.openPage(pageId, args.newTab);
    if (opened.is_err()) return ApiResult<OpenPageResult>::err(opened.unwrap_err());
    if (!opened.unwrap()) {
        return fail<OpenPageResult>(ErrorCode::InternalError, QStringLiteral("Failed to open page: ") + pageId);
    }
    return ApiResult<OpenPageResult>::ok(OpenPageResult{pageId, true});
}

ApiResult<ListBlocksResult> blocksList(const ExecutionContext& ctx, const QString& rawPageId) {
    auto g = guard<ListBlocksResult>(ctx, capability::kDocumentRead);
    if (g.failure) return *g.failure;
    if (!ctx.services.documents) {
        return fail<ListBlocksResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const auto pageId = trimmed(rawPageId);
    if (pageId.isEmpty()) {
        return fail<ListBlocksResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                      QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (!g.store->page(pageId)) {
        return fail<ListBlocksResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                      QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Read);
    if (adapter.is_err()) return ApiResult<ListBlocksResult>::err(adapter.unwrap_err());
    auto listed = adapter.unwrap()->listBlocks();
    if (listed.is_err()) return ApiResult<ListBlocksResult>::err(listed.unwrap_err());
    return ApiResult<ListBlocksResult>::ok(ListBlocksResult{pageId, listed.unwrap().revision, std::move(listed.unwrap().blocks)});
}

ApiResult<UpdateBlockResult> blocksUpdate(const ExecutionContext& ctx, const UpdateBlockArgs& args) {
    auto g = guard<UpdateBlockResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (const auto invalid = validateBlock(args.block)) return ApiResult<UpdateBlockResult>::err(*invalid);
    if (!ctx.services.documents) {
        return fail<UpdateBlockResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<UpdateBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto decoded = decodeBlockHandle(args.handle);
    if (!decoded) {
        return fail<UpdateBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.handle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
    }
    if (args.expectedRevision.isEmpty()) {
        return fail<UpdateBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("expectedRevision is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.expectedRevision")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<UpdateBlockResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                       QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<UpdateBlockResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                       QJsonObject{{QStringLiteral("pageId"), pageId},
                                                   {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write, decoded->registrationId);
    if (adapter.is_err()) return ApiResult<UpdateBlockResult>::err(adapter.unwrap_err());

    EditPlan plan;
    plan.kind = EditPlan::Kind::UpdateBlock;
    plan.block = args.block;
    Precondition precondition;
    precondition.expectedRevision = args.expectedRevision;
    precondition.origin = QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("blockHandle"), args.handle}};
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<UpdateBlockResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<UpdateBlockResult>::err(outcome.unwrap_err());
    const auto& out = outcome.unwrap();
    return ApiResult<UpdateBlockResult>::ok(UpdateBlockResult{pageId, out.revision, out.durability, out.handle,
                                                              out.type.isEmpty() ? args.block.type : out.type});
}

ApiResult<DeleteBlockResult> blocksDelete(const ExecutionContext& ctx, const DeleteBlockArgs& args) {
    auto g = guard<DeleteBlockResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (!ctx.services.documents) {
        return fail<DeleteBlockResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<DeleteBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto decoded = decodeBlockHandle(args.handle);
    if (!decoded) {
        return fail<DeleteBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.handle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
    }
    if (args.expectedRevision.isEmpty()) {
        return fail<DeleteBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("expectedRevision is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.expectedRevision")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<DeleteBlockResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                       QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<DeleteBlockResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                       QJsonObject{{QStringLiteral("pageId"), pageId},
                                                   {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write, decoded->registrationId);
    if (adapter.is_err()) return ApiResult<DeleteBlockResult>::err(adapter.unwrap_err());

    EditPlan plan;
    plan.kind = EditPlan::Kind::DeleteBlock;
    Precondition precondition;
    precondition.expectedRevision = args.expectedRevision;
    precondition.origin = QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("blockHandle"), args.handle}};
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<DeleteBlockResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<DeleteBlockResult>::err(outcome.unwrap_err());
    return ApiResult<DeleteBlockResult>::ok(DeleteBlockResult{pageId, outcome.unwrap().revision, outcome.unwrap().durability, true});
}

ApiResult<MoveBlockResult> blocksMove(const ExecutionContext& ctx, const MoveBlockArgs& args) {
    auto g = guard<MoveBlockResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (!ctx.services.documents) {
        return fail<MoveBlockResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<MoveBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (args.position != QLatin1String("before") && args.position != QLatin1String("after")) {
        return fail<MoveBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("position must be 'before' or 'after'"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.position")}, {QStringLiteral("reason"), QStringLiteral("enum")}});
    }
    if (args.handle == args.targetHandle) {
        return fail<MoveBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("handle and targetHandle must refer to different blocks"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.targetHandle")}, {QStringLiteral("reason"), QStringLiteral("same-block")}});
    }
    const auto decoded = decodeBlockHandle(args.handle);
    if (!decoded) {
        return fail<MoveBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.handle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
    }
    const auto decodedTarget = decodeBlockHandle(args.targetHandle);
    if (!decodedTarget) {
        return fail<MoveBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("The target block handle is not valid"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.targetHandle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
    }
    if (args.expectedRevision.isEmpty()) {
        return fail<MoveBlockResult>(ErrorCode::InvalidArguments, QStringLiteral("expectedRevision is required"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.expectedRevision")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<MoveBlockResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                     QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<MoveBlockResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                     QJsonObject{{QStringLiteral("pageId"), pageId},
                                                 {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write, decoded->registrationId);
    if (adapter.is_err()) return ApiResult<MoveBlockResult>::err(adapter.unwrap_err());

    EditPlan plan;
    plan.kind = EditPlan::Kind::MoveBlock;
    plan.position = args.position;
    plan.targetHandle = args.targetHandle;
    Precondition precondition;
    precondition.expectedRevision = args.expectedRevision;
    precondition.origin = QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("blockHandle"), args.handle}};
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<MoveBlockResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<MoveBlockResult>::err(outcome.unwrap_err());
    return ApiResult<MoveBlockResult>::ok(MoveBlockResult{pageId, outcome.unwrap().revision, outcome.unwrap().durability, outcome.unwrap().handle});
}

ApiResult<DocumentsEditResult> documentsEdit(const ExecutionContext& ctx, const DocumentsEditArgs& args) {
    auto g = guard<DocumentsEditResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (const auto invalid = validateBatchSteps(args.operations)) return ApiResult<DocumentsEditResult>::err(*invalid);
    if (!ctx.services.documents) {
        return fail<DocumentsEditResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<DocumentsEditResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (args.expectedRevision.isEmpty()) {
        return fail<DocumentsEditResult>(ErrorCode::InvalidArguments, QStringLiteral("expectedRevision is required"),
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.expectedRevision")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<DocumentsEditResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                         QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<DocumentsEditResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                         QJsonObject{{QStringLiteral("pageId"), pageId},
                                                     {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }
    const auto firstDecoded = decodeBlockHandle(args.operations.first().handle);
    const QString preferredReg = firstDecoded ? firstDecoded->registrationId : QString();
    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write, preferredReg);
    if (adapter.is_err()) return ApiResult<DocumentsEditResult>::err(adapter.unwrap_err());

    EditPlan plan;
    plan.kind = EditPlan::Kind::BatchEdit;
    plan.steps = args.operations;
    Precondition precondition;
    precondition.expectedRevision = args.expectedRevision;
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<DocumentsEditResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<DocumentsEditResult>::err(outcome.unwrap_err());
    const auto& out = outcome.unwrap();
    return ApiResult<DocumentsEditResult>::ok(DocumentsEditResult{
        pageId, out.revision, out.durability,
        out.appliedCount > 0 ? out.appliedCount : static_cast<int>(args.operations.size()),
        out.inserted});
}

ApiResult<SelectionGetResult> selectionGet(const ExecutionContext& ctx) {
    auto g = guard<SelectionGetResult>(ctx, capability::kContextRead);
    if (g.failure) return *g.failure;
    if (!ctx.origin) {
        return fail<SelectionGetResult>(ErrorCode::PermissionDenied, QStringLiteral("This operation needs an origin the caller does not have"),
                                        QJsonObject{{QStringLiteral("capability"), capability::kContextRead}});
    }
    if (!ctx.origin->selection.has_value()) {
        return fail<SelectionGetResult>(ErrorCode::NotFound, QStringLiteral("No selection context is available"),
                                        QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-selection")}});
    }
    const auto& sel = *ctx.origin->selection;
    SelectionGetResult result;
    result.workspace = g.store->token();
    result.pageId = ctx.origin->pageId;
    result.blockHandle = ctx.origin->blockHandle;
    result.text = sel.text;
    result.start = sel.start;
    result.end = sel.end;
    result.editable = sel.editable;
    return ApiResult<SelectionGetResult>::ok(std::move(result));
}

ApiResult<ReplaceSelectionResult> selectionReplace(const ExecutionContext& ctx, const ReplaceSelectionArgs& args) {
    auto g = guard<ReplaceSelectionResult>(ctx, capability::kDocumentWrite);
    if (g.failure) return *g.failure;
    if (!ctx.origin) {
        return fail<ReplaceSelectionResult>(ErrorCode::PermissionDenied, QStringLiteral("This operation needs an origin the caller does not have"),
                                            QJsonObject{{QStringLiteral("capability"), capability::kContextRead}});
    }
    const auto textBytes = args.text.toUtf8().size();
    if (textBytes > limits::kMaxStringBytes) {
        return fail<ReplaceSelectionResult>(ErrorCode::LimitExceeded, QStringLiteral("Replacement text exceeds maximum string size"),
                                            QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxStringBytes")},
                                                        {QStringLiteral("max"), limits::kMaxStringBytes},
                                                        {QStringLiteral("actual"), static_cast<qint64>(textBytes)}});
    }
    if (hasUnpairedSurrogate(args.text)) {
        return fail<ReplaceSelectionResult>(ErrorCode::InvalidArguments, QStringLiteral("Replacement text is not valid Unicode"),
                                            QJsonObject{{QStringLiteral("path"), QStringLiteral("params.text")},
                                                        {QStringLiteral("reason"), QStringLiteral("invalid-text")}});
    }
    if (!ctx.origin->selection.has_value()) {
        return fail<ReplaceSelectionResult>(ErrorCode::NotFound, QStringLiteral("No selection context is available"),
                                            QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-selection")}});
    }
    const auto& sel = *ctx.origin->selection;
    if (!sel.editable) {
        return fail<ReplaceSelectionResult>(ErrorCode::ReadOnly, QStringLiteral("The selection is not editable"),
                                            QJsonObject{{QStringLiteral("pageId"), ctx.origin->pageId},
                                                        {QStringLiteral("reason"), QStringLiteral("read-only")}});
    }
    if (!ctx.services.documents) {
        return fail<ReplaceSelectionResult>(ErrorCode::UnsupportedOperation, QStringLiteral("Document access is not available"));
    }
    const QString pageId = trimmed(ctx.origin->pageId);
    if (pageId.isEmpty()) {
        return fail<ReplaceSelectionResult>(ErrorCode::NotFound, QStringLiteral("No selection context is available"),
                                            QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-selection")}});
    }
    const auto record = g.store->page(pageId);
    if (!record) {
        return fail<ReplaceSelectionResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                            QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (record->kind != PageKind::Note || record->row.readOnly) {
        return fail<ReplaceSelectionResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                            QJsonObject{{QStringLiteral("pageId"), pageId},
                                                        {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
    }

    QString preferredReg;
    if (!ctx.origin->blockHandle.isEmpty()) {
        const auto decoded = decodeBlockHandle(ctx.origin->blockHandle);
        if (!decoded) {
            return fail<ReplaceSelectionResult>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"),
                                                QJsonObject{{QStringLiteral("path"), QStringLiteral("origin.blockHandle")},
                                                            {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
        }
        preferredReg = decoded->registrationId;
    }

    auto adapter = ctx.services.documents->adapterFor(pageId, DocumentIntent::Write, preferredReg);
    if (adapter.is_err()) return ApiResult<ReplaceSelectionResult>::err(adapter.unwrap_err());

    EditPlan plan;
    plan.kind = EditPlan::Kind::ReplaceSelection;
    plan.anchorId = sel.anchorId;
    plan.selectionStart = sel.start;
    plan.selectionEnd = sel.end;
    plan.expectedText = sel.text;
    plan.replacementText = args.text;

    Precondition precondition;
    precondition.origin = QJsonObject{{QStringLiteral("pageId"), pageId},
                                      {QStringLiteral("blockHandle"), ctx.origin->blockHandle}};
    ApplyOptions options;
    options.flush = args.flush;
    if (ctx.cancellation.isCancelled()) {
        return fail<ReplaceSelectionResult>(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"));
    }
    const auto outcome = adapter.unwrap()->apply(plan, precondition, options);
    if (outcome.is_err()) return ApiResult<ReplaceSelectionResult>::err(outcome.unwrap_err());
    return ApiResult<ReplaceSelectionResult>::ok(
        ReplaceSelectionResult{pageId, outcome.unwrap().revision, outcome.unwrap().durability, true});
}

ApiResult<ListNotebooksResult> notebooksList(const ExecutionContext& ctx, const ListNotebooksArgs& args) {
    auto g = guard<ListNotebooksResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    if (args.limit < 1 || args.limit > 200) {
        return fail<ListNotebooksResult>(ErrorCode::InvalidArguments, QStringLiteral("limit must be between 1 and 200"),
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.limit")}, {QStringLiteral("reason"), QStringLiteral("range")}});
    }
    if (args.offset < 0) {
        return fail<ListNotebooksResult>(ErrorCode::InvalidArguments, QStringLiteral("offset must be >= 0"),
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.offset")}, {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }
    const auto allNotebooks = g.store->notebooks();
    const auto allPages = g.store->pages();
    QHash<QString, int> pageCounts;
    for (const auto& p : allPages) {
        if (!p.notebookId.isEmpty()) pageCounts[p.notebookId] += 1;
    }

    ListNotebooksResult out;
    out.total = static_cast<int>(allNotebooks.size());
    out.limit = args.limit;
    out.offset = args.offset;
    const int start = std::min(args.offset, out.total);
    const int end = std::min(out.total, start + args.limit);
    out.notebooks.reserve(end - start);
    for (int i = start; i < end; ++i) {
        const auto& nb = allNotebooks.at(i);
        out.notebooks.append(NotebookSummary{nb.notebookId, nb.name, pageCounts.value(nb.notebookId, 0)});
    }
    out.hasMore = (end < out.total);
    return ApiResult<ListNotebooksResult>::ok(std::move(out));
}

ApiResult<ListPagesResult> pagesList(const ExecutionContext& ctx, const ListPagesArgs& args) {
    auto g = guard<ListPagesResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    if (args.limit < 1 || args.limit > 200) {
        return fail<ListPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("limit must be between 1 and 200"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.limit")}, {QStringLiteral("reason"), QStringLiteral("range")}});
    }
    if (args.offset < 0) {
        return fail<ListPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("offset must be >= 0"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.offset")}, {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }
    const auto nbId = trimmed(args.notebookId);
    const auto parentId = trimmed(args.parentPageId);
    if (!args.notebookId.isEmpty() && nbId.isEmpty()) {
        return fail<ListPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("notebookId must not be blank"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.notebookId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (!args.parentPageId.isEmpty() && parentId.isEmpty()) {
        return fail<ListPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("parentPageId must not be blank"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.parentPageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (args.loose && (!nbId.isEmpty() || !parentId.isEmpty())) {
        return fail<ListPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("loose: true cannot be combined with notebookId or parentPageId"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.loose")}, {QStringLiteral("reason"), QStringLiteral("conflict")}});
    }

    QList<PageRow> filtered;
    for (const auto& p : g.store->pages()) {
        if (args.loose) {
            if (!p.notebookId.isEmpty() || !p.parentId.isEmpty()) continue;
        } else {
            if (!nbId.isEmpty() && p.notebookId != nbId) continue;
            if (!parentId.isEmpty() && p.parentId != parentId) continue;
        }
        filtered.append(p);
    }

    ListPagesResult out;
    out.total = static_cast<int>(filtered.size());
    out.limit = args.limit;
    out.offset = args.offset;
    const int start = std::min(args.offset, out.total);
    const int end = std::min(out.total, start + args.limit);
    out.pages.reserve(end - start);
    for (int i = start; i < end; ++i) out.pages.append(filtered.at(i));
    out.hasMore = (end < out.total);
    return ApiResult<ListPagesResult>::ok(std::move(out));
}

ApiResult<SearchPagesResult> pagesSearch(const ExecutionContext& ctx, const SearchPagesArgs& args) {
    auto g = guard<SearchPagesResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    const auto query = trimmed(args.query);
    if (query.isEmpty()) {
        return fail<SearchPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("Search query is required"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.query")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (args.limit < 1 || args.limit > 200) {
        return fail<SearchPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("limit must be between 1 and 200"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.limit")}, {QStringLiteral("reason"), QStringLiteral("range")}});
    }
    if (args.offset < 0) {
        return fail<SearchPagesResult>(ErrorCode::InvalidArguments, QStringLiteral("offset must be >= 0"),
                                       QJsonObject{{QStringLiteral("path"), QStringLiteral("params.offset")}, {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }

    const auto hits = g.store->searchPages(query, 200);
    SearchPagesResult out;
    out.query = query;
    out.scope = QStringLiteral("saved");
    out.total = static_cast<int>(hits.size());
    const int start = std::min(args.offset, out.total);
    const int end = std::min(out.total, start + args.limit);
    out.results.reserve(end - start);
    for (int i = start; i < end; ++i) out.results.append(hits.at(i));
    out.hasMore = (end < out.total);
    return ApiResult<SearchPagesResult>::ok(std::move(out));
}

ApiResult<MovePageResult> pagesMove(const ExecutionContext& ctx, const MovePageArgs& args) {
    auto g = guard<MovePageResult>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<MovePageResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                    QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto notebookId = trimmed(args.notebookId);
    const auto parentId = trimmed(args.parentPageId);
    if (!args.notebookId.isEmpty() && notebookId.isEmpty()) {
        return fail<MovePageResult>(ErrorCode::InvalidArguments, QStringLiteral("notebookId must not be blank"),
                                    QJsonObject{{QStringLiteral("path"), QStringLiteral("params.notebookId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (!args.parentPageId.isEmpty() && parentId.isEmpty()) {
        return fail<MovePageResult>(ErrorCode::InvalidArguments, QStringLiteral("parentPageId must not be blank"),
                                    QJsonObject{{QStringLiteral("path"), QStringLiteral("params.parentPageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const bool hasNotebook = !notebookId.isEmpty();
    const bool hasParent = !parentId.isEmpty();
    const int destinations = (hasNotebook ? 1 : 0) + (hasParent ? 1 : 0) + (args.loose ? 1 : 0);
    if (destinations != 1) {
        return fail<MovePageResult>(ErrorCode::InvalidArguments, QStringLiteral("Provide exactly one of notebookId, parentPageId, or loose: true"),
                                    QJsonObject{{QStringLiteral("reason"), QStringLiteral("destination-count")}});
    }

    const auto page = g.store->page(pageId);
    if (!page) {
        return fail<MovePageResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                    QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    if (page->kind != PageKind::Note || page->row.readOnly) {
        const auto reason = page->kind == PageKind::BuiltIn ? QStringLiteral("built-in")
            : page->kind == PageKind::File                  ? QStringLiteral("file-page")
            : !page->readOnlyReason.isEmpty()               ? page->readOnlyReason
                                                            : QStringLiteral("read-only");
        return fail<MovePageResult>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"),
                                    QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("reason"), reason}});
    }

    if (hasParent) {
        if (parentId == pageId) {
            return fail<MovePageResult>(ErrorCode::InvalidArguments, QStringLiteral("A page cannot be moved under itself"),
                                        QJsonObject{{QStringLiteral("path"), QStringLiteral("params.parentPageId")}, {QStringLiteral("reason"), QStringLiteral("cycle")}});
        }
        const auto parent = g.store->page(parentId);
        if (!parent) {
            return fail<MovePageResult>(ErrorCode::NotFound, QStringLiteral("Parent page not found: ") + parentId,
                                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), parentId}});
        }
        if (parent->kind == PageKind::BuiltIn || parent->kind == PageKind::File) {
            return fail<MovePageResult>(ErrorCode::ReadOnly, QStringLiteral("Target parent page cannot hold subpages"),
                                        QJsonObject{{QStringLiteral("pageId"), parentId},
                                                    {QStringLiteral("reason"), parent->kind == PageKind::BuiltIn ? QStringLiteral("built-in") : QStringLiteral("file-page")}});
        }
        QHash<QString, QString> parentById;
        for (const auto& row : g.store->pages()) parentById.insert(row.pageId, row.parentId);
        QSet<QString> visited;
        for (QString cur = parentId; !cur.isEmpty() && !visited.contains(cur); cur = parentById.value(cur)) {
            if (cur == pageId) {
                return fail<MovePageResult>(ErrorCode::InvalidArguments, QStringLiteral("Cannot move a page into one of its own descendants"),
                                            QJsonObject{{QStringLiteral("path"), QStringLiteral("params.parentPageId")}, {QStringLiteral("reason"), QStringLiteral("cycle")}});
            }
            visited.insert(cur);
        }
    } else if (hasNotebook) {
        if (!g.store->notebookExists(notebookId)) {
            return fail<MovePageResult>(ErrorCode::NotFound, QStringLiteral("Notebook not found: ") + notebookId,
                                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("notebook")}, {QStringLiteral("id"), notebookId}});
        }
    }

    if (!g.store->movePage(pageId, notebookId, parentId, args.loose)) {
        return fail<MovePageResult>(ErrorCode::SaveFailed, QStringLiteral("Failed to move page"),
                                    QJsonObject{{QStringLiteral("stage"), QStringLiteral("move")}});
    }
    const auto updated = g.store->page(pageId);
    if (!updated) {
        return fail<MovePageResult>(ErrorCode::SaveFailed, QStringLiteral("Moved page could not be verified"),
                                    QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
    }
    return ApiResult<MovePageResult>::ok(MovePageResult{pageId, updated->row.notebookId, updated->row.parentId, updated->depth});
}

ApiResult<ListTrashResult> trashList(const ExecutionContext& ctx, const ListTrashArgs& args) {
    auto g = guard<ListTrashResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    if (args.limit < 1 || args.limit > 200) {
        return fail<ListTrashResult>(ErrorCode::InvalidArguments, QStringLiteral("limit must be between 1 and 200"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.limit")}, {QStringLiteral("reason"), QStringLiteral("range")}});
    }
    if (args.offset < 0) {
        return fail<ListTrashResult>(ErrorCode::InvalidArguments, QStringLiteral("offset must be >= 0"),
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.offset")}, {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }
    const auto all = g.store->trashedPages();
    ListTrashResult out;
    out.total = static_cast<int>(all.size());
    out.limit = args.limit;
    out.offset = args.offset;
    const int start = std::min(args.offset, out.total);
    const int end = std::min(out.total, start + args.limit);
    out.items.reserve(end - start);
    for (int i = start; i < end; ++i) out.items.append(all.at(i));
    out.hasMore = (end < out.total);
    return ApiResult<ListTrashResult>::ok(std::move(out));
}

ApiResult<RestoreTrashResult> trashRestore(const ExecutionContext& ctx, const QString& rawPageId) {
    auto g = guard<RestoreTrashResult>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto pageId = trimmed(rawPageId);
    if (pageId.isEmpty()) {
        return fail<RestoreTrashResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                        QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")}, {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    bool found = false;
    for (const auto& item : g.store->trashedPages()) {
        if (item.pageId == pageId) {
            found = true;
            break;
        }
    }
    if (!found) {
        return fail<RestoreTrashResult>(ErrorCode::NotFound, QStringLiteral("Trashed page not found: ") + pageId,
                                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("trashed-page")}, {QStringLiteral("id"), pageId}});
    }
    if (!g.store->restoreTrashedPage(pageId)) {
        return fail<RestoreTrashResult>(ErrorCode::SaveFailed, QStringLiteral("Failed to restore trashed page"),
                                        QJsonObject{{QStringLiteral("stage"), QStringLiteral("restore")}});
    }
    return ApiResult<RestoreTrashResult>::ok(RestoreTrashResult{pageId, true});
}

namespace {

bool isValidIsoDate(const QString& date) {
    static const QRegularExpression kIsoDateRe(QStringLiteral("^\\d{4}-\\d{2}-\\d{2}$"));
    return kIsoDateRe.match(date).hasMatch() && QDate::fromString(date, Qt::ISODate).isValid();
}

constexpr QLatin1StringView kTemplatesNotebookId("00000000-0000-0000-0000-000000000002");

QJsonObject pageSummaryToJson(const PageRow& row) {
    return QJsonObject{{QStringLiteral("pageId"), row.pageId},
                       {QStringLiteral("title"), row.title},
                       {QStringLiteral("notebookId"), nullableString(row.notebookId)},
                       {QStringLiteral("parentId"), nullableString(row.parentId)},
                       {QStringLiteral("depth"), row.depth},
                       {QStringLiteral("kind"), pageKindString(row.kind)},
                       {QStringLiteral("readOnly"), row.readOnly},
                       {QStringLiteral("createdAt"), nullableString(row.createdAt)},
                       {QStringLiteral("updatedAt"), nullableString(row.updatedAt)}};
}

} // namespace

ApiResult<JournalDailyResult> journalDaily(const ExecutionContext& ctx, const QString& rawDate) {
    auto g = guard<JournalDailyResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    const auto date = trimmed(rawDate);
    if (!isValidIsoDate(date)) {
        return fail<JournalDailyResult>(ErrorCode::InvalidArguments, QStringLiteral("date must be a valid ISO date (yyyy-MM-dd)"),
                                        QJsonObject{{QStringLiteral("path"), QStringLiteral("params.date")},
                                                    {QStringLiteral("reason"), QStringLiteral("format")}});
    }
    const auto pageId = g.store->dailyPageId(date);
    return ApiResult<JournalDailyResult>::ok(JournalDailyResult{
        date,
        !pageId.isEmpty(),
        pageId,
        g.store->journalPathPattern(),
    });
}

ApiResult<JournalEnsureDailyResult> journalEnsureDaily(const ExecutionContext& ctx, const QString& rawDate) {
    auto g = guard<JournalEnsureDailyResult>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;
    const auto date = trimmed(rawDate);
    if (!isValidIsoDate(date)) {
        return fail<JournalEnsureDailyResult>(ErrorCode::InvalidArguments, QStringLiteral("date must be a valid ISO date (yyyy-MM-dd)"),
                                              QJsonObject{{QStringLiteral("path"), QStringLiteral("params.date")},
                                                          {QStringLiteral("reason"), QStringLiteral("format")}});
    }
    const auto existing = g.store->dailyPageId(date);
    const auto pageId = g.store->ensureDailyPage(date);
    if (pageId.isEmpty()) {
        return fail<JournalEnsureDailyResult>(ErrorCode::SaveFailed, QStringLiteral("Failed to ensure daily journal page"),
                                              QJsonObject{{QStringLiteral("stage"), QStringLiteral("create")}});
    }
    return ApiResult<JournalEnsureDailyResult>::ok(JournalEnsureDailyResult{
        date,
        pageId,
        existing.isEmpty(),
    });
}

ApiResult<ListTemplatesResult> templatesList(const ExecutionContext& ctx, const ListTemplatesArgs& args) {
    auto g = guard<ListTemplatesResult>(ctx, capability::kWorkspaceRead);
    if (g.failure) return *g.failure;
    if (args.limit < 1 || args.limit > 200) {
        return fail<ListTemplatesResult>(ErrorCode::InvalidArguments, QStringLiteral("limit must be between 1 and 200"),
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.limit")},
                                                     {QStringLiteral("reason"), QStringLiteral("range")}});
    }
    if (args.offset < 0) {
        return fail<ListTemplatesResult>(ErrorCode::InvalidArguments, QStringLiteral("offset must be >= 0"),
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.offset")},
                                                     {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }
    QList<PageRow> filtered;
    for (const auto& p : g.store->pages()) {
        if (p.notebookId == kTemplatesNotebookId && p.kind != PageKind::BuiltIn) {
            filtered.append(p);
        }
    }
    ListTemplatesResult out;
    out.total = static_cast<int>(filtered.size());
    out.limit = args.limit;
    out.offset = args.offset;
    const int start = std::min(args.offset, out.total);
    const int end = std::min(out.total, start + args.limit);
    out.templates.reserve(end - start);
    for (int i = start; i < end; ++i) out.templates.append(filtered.at(i));
    out.hasMore = (end < out.total);
    return ApiResult<ListTemplatesResult>::ok(std::move(out));
}

ApiResult<QString> pagesCreateFromTemplate(const ExecutionContext& ctx, const CreateFromTemplateArgs& args) {
    auto g = guard<QString>(ctx, capability::kWorkspaceWrite);
    if (g.failure) return *g.failure;

    const auto templatePageId = trimmed(args.templatePageId);
    if (templatePageId.isEmpty()) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("templatePageId is required"),
                             QJsonObject{{QStringLiteral("path"), QStringLiteral("params.templatePageId")},
                                         {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto title = trimmed(args.title);
    if (!args.title.isEmpty() && title.isEmpty()) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("title must not be blank"),
                             QJsonObject{{QStringLiteral("path"), QStringLiteral("params.title")},
                                         {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto notebookId = trimmed(args.notebookId);
    if (!args.notebookId.isEmpty() && notebookId.isEmpty()) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("notebookId must not be blank"),
                             QJsonObject{{QStringLiteral("path"), QStringLiteral("params.notebookId")},
                                         {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    const auto parentId = trimmed(args.parentPageId);
    if (!args.parentPageId.isEmpty() && parentId.isEmpty()) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("parentPageId must not be blank"),
                             QJsonObject{{QStringLiteral("path"), QStringLiteral("params.parentPageId")},
                                         {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }

    const bool hasParent = !parentId.isEmpty();
    const bool hasNotebook = !notebookId.isEmpty();
    if (hasParent && (hasNotebook || args.loose)) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("parentPageId cannot be combined with notebookId or loose"),
                             QJsonObject{{QStringLiteral("path"), QStringLiteral("params.parentPageId")},
                                         {QStringLiteral("reason"), QStringLiteral("conflict")}});
    }
    if (args.loose && hasNotebook) {
        return fail<QString>(ErrorCode::InvalidArguments, QStringLiteral("loose: true cannot be combined with notebookId"),
                             QJsonObject{{QStringLiteral("path"), QStringLiteral("params.loose")},
                                         {QStringLiteral("reason"), QStringLiteral("conflict")}});
    }

    const auto tmpl = g.store->page(templatePageId);
    if (!tmpl) {
        return fail<QString>(ErrorCode::NotFound, QStringLiteral("Template page not found: ") + templatePageId,
                             QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), templatePageId}});
    }
    if (tmpl->kind == PageKind::File) {
        return fail<QString>(ErrorCode::ReadOnly, QStringLiteral("File pages cannot be used as templates"),
                             QJsonObject{{QStringLiteral("pageId"), templatePageId}, {QStringLiteral("reason"), QStringLiteral("file-page")}});
    }

    QString targetNotebookId;
    QString targetParentId;
    int depth = 0;
    if (hasParent) {
        const auto parent = g.store->page(parentId);
        if (!parent) {
            return fail<QString>(ErrorCode::NotFound, QStringLiteral("Parent page not found: ") + parentId,
                                 QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), parentId}});
        }
        if (parent->kind == PageKind::BuiltIn || parent->kind == PageKind::File) {
            return fail<QString>(ErrorCode::ReadOnly, QStringLiteral("Target parent page cannot hold subpages"),
                                 QJsonObject{{QStringLiteral("pageId"), parentId},
                                             {QStringLiteral("reason"), parent->kind == PageKind::BuiltIn ? QStringLiteral("built-in") : QStringLiteral("file-page")}});
        }
        targetParentId = parent->row.pageId;
        targetNotebookId = parent->row.notebookId;
        depth = parent->depth + 1;
    } else if (hasNotebook) {
        if (!g.store->notebookExists(notebookId)) {
            return fail<QString>(ErrorCode::NotFound, QStringLiteral("Notebook not found: ") + notebookId,
                                 QJsonObject{{QStringLiteral("kind"), QStringLiteral("notebook")}, {QStringLiteral("id"), notebookId}});
        }
        targetNotebookId = notebookId;
        depth = 0;
    } else {
        // Both loose: true and default (no destination) pass empty notebookId/parentId to createPageFromTemplate;
        // for loose: true we move the created page to loose afterwards since DataStore::createPage defaults to the default notebook.
        targetNotebookId = QString();
        targetParentId = QString();
        depth = 0;
    }

    const auto pageId = g.store->createPageFromTemplate(templatePageId, title, targetParentId, targetNotebookId, depth, args.expandMacros);
    if (pageId.isEmpty()) {
        return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Failed to create page from template"),
                             QJsonObject{{QStringLiteral("stage"), QStringLiteral("create")}});
    }
    if (args.loose) {
        if (!g.store->movePage(pageId, QString(), QString(), true)) {
            return fail<QString>(ErrorCode::SaveFailed, QStringLiteral("Failed to place created page as loose note"),
                                 QJsonObject{{QStringLiteral("stage"), QStringLiteral("move")}});
        }
    }
    return ApiResult<QString>::ok(pageId);
}

ApiResult<ListPageHistoryResult> pagesHistoryList(const ExecutionContext& ctx, const ListPageHistoryArgs& args) {
    auto g = guard<ListPageHistoryResult>(ctx, capability::kDocumentRead);
    if (g.failure) return *g.failure;
    const auto pageId = trimmed(args.pageId);
    if (pageId.isEmpty()) {
        return fail<ListPageHistoryResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                           QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")},
                                                       {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (args.limit < 1 || args.limit > 200) {
        return fail<ListPageHistoryResult>(ErrorCode::InvalidArguments, QStringLiteral("limit must be between 1 and 200"),
                                           QJsonObject{{QStringLiteral("path"), QStringLiteral("params.limit")},
                                                       {QStringLiteral("reason"), QStringLiteral("range")}});
    }
    if (args.offset < 0) {
        return fail<ListPageHistoryResult>(ErrorCode::InvalidArguments, QStringLiteral("offset must be >= 0"),
                                           QJsonObject{{QStringLiteral("path"), QStringLiteral("params.offset")},
                                                       {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }
    if (!g.store->page(pageId)) {
        return fail<ListPageHistoryResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                           QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    const auto all = g.store->pageHistory(pageId);
    ListPageHistoryResult out;
    out.pageId = pageId;
    out.total = static_cast<int>(all.size());
    out.limit = args.limit;
    out.offset = args.offset;
    const int start = std::min(args.offset, out.total);
    const int end = std::min(out.total, start + args.limit);
    out.entries.reserve(end - start);
    for (int i = start; i < end; ++i) out.entries.append(all.at(i));
    out.hasMore = (end < out.total);
    return ApiResult<ListPageHistoryResult>::ok(std::move(out));
}

ApiResult<GetPageHistoryResult> pagesHistoryGet(const ExecutionContext& ctx, const QString& rawPageId, qint64 entryId) {
    auto g = guard<GetPageHistoryResult>(ctx, capability::kDocumentRead);
    if (g.failure) return *g.failure;
    const auto pageId = trimmed(rawPageId);
    if (pageId.isEmpty()) {
        return fail<GetPageHistoryResult>(ErrorCode::InvalidArguments, QStringLiteral("Page id is required"),
                                          QJsonObject{{QStringLiteral("path"), QStringLiteral("params.pageId")},
                                                      {QStringLiteral("reason"), QStringLiteral("minLength")}});
    }
    if (entryId < 0) {
        return fail<GetPageHistoryResult>(ErrorCode::InvalidArguments, QStringLiteral("entryId must be >= 0"),
                                          QJsonObject{{QStringLiteral("path"), QStringLiteral("params.entryId")},
                                                      {QStringLiteral("reason"), QStringLiteral("minimum")}});
    }
    if (!g.store->page(pageId)) {
        return fail<GetPageHistoryResult>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId,
                                          QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    for (const auto& entry : g.store->pageHistory(pageId)) {
        if (entry.id == entryId) {
            return ApiResult<GetPageHistoryResult>::ok(GetPageHistoryResult{pageId, entry});
        }
    }
    return fail<GetPageHistoryResult>(ErrorCode::NotFound, QStringLiteral("History entry not found: %1").arg(entryId),
                                      QJsonObject{{QStringLiteral("kind"), QStringLiteral("history-entry")},
                                                  {QStringLiteral("id"), entryId}});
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
 "PageSummary":{"type":"object","additionalProperties":false,
  "required":["pageId","title","notebookId","parentId","depth","kind","readOnly","createdAt","updatedAt"],
  "properties":{"pageId":{"type":"string"},"title":{"type":"string"},
   "notebookId":{"type":["string","null"]},"parentId":{"type":["string","null"]},"depth":{"type":"integer","minimum":0},
   "kind":{"enum":["note","built-in","file"]},"readOnly":{"type":"boolean"},
   "createdAt":{"type":["string","null"]},"updatedAt":{"type":["string","null"]}}},
 "Block":{"oneOf":[
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"paragraph"},"text":{"type":"string"}}},
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"code"},"text":{"type":"string"},
    "language":{"type":"string","maxLength":64,"pattern":"^[A-Za-z0-9_+#.-]*$"}}},
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"heading"},"text":{"type":"string"},
    "headingLevel":{"type":"integer","minimum":1,"maximum":6}}},
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"todo"},"text":{"type":"string"},
    "checked":{"type":"boolean"}}},
  {"type":"object","additionalProperties":false,"required":["type","text"],
   "properties":{"type":{"const":"quote"},"text":{"type":"string"}}},
  {"type":"object","additionalProperties":false,"required":["type"],
   "properties":{"type":{"const":"divider"}}}]},
 "BlockItem":{"type":"object","additionalProperties":false,"required":["handle","type"],
  "properties":{"handle":{"type":"string"},"type":{"type":"string"},"text":{"type":"string"},
   "language":{"type":"string"},"headingLevel":{"type":"integer"},"checked":{"type":"boolean"},
   "collapsed":{"type":"boolean"},"depth":{"type":"integer"}}}
})JSON";

QJsonObject schemaWithDefs(const QString& body) {
    return parseSchema((QStringLiteral("{") + body + QStringLiteral(",") + QString::fromLatin1(kDefs) + QStringLiteral("}")).toUtf8().constData());
}

const QString kSelectorProps = QStringLiteral(
    "\"pageId\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":128},\"title\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":1024}");

PageSelector selectorFrom(const QJsonObject& p) {
    return PageSelector{p.value(QStringLiteral("pageId")).toString(), p.value(QStringLiteral("title")).toString()};
}

BlockSpec blockSpecFromJson(const QJsonObject& b) {
    BlockSpec spec;
    spec.type = b.value(QStringLiteral("type")).toString();
    spec.text = b.value(QStringLiteral("text")).toString();
    spec.language = b.value(QStringLiteral("language")).toString();
    if (b.contains(QStringLiteral("headingLevel"))) {
        spec.headingLevel = b.value(QStringLiteral("headingLevel")).toInt();
    } else if (spec.type == QLatin1String("heading")) {
        spec.headingLevel = 1;
    }
    spec.checked = b.value(QStringLiteral("checked")).toBool(false);
    return spec;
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
        op.summary = QStringLiteral("Insert blocks right after the caller's origin block or after a block handle.");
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
  "properties":{"handle":{"type":"string"},"type":{"enum":["paragraph","code","heading","todo","quote","divider"]}}}}})JSON"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            InsertBlocksArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            const auto target = p.value(QStringLiteral("target")).toObject();
            args.targetKind = target.value(QStringLiteral("kind")).toString();
            args.targetHandle = target.value(QStringLiteral("handle")).toString();
            if (p.contains(QStringLiteral("expectedRevision"))) args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            for (const auto& entry : p.value(QStringLiteral("blocks")).toArray()) {
                args.blocks.append(blockSpecFromJson(entry.toObject()));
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
    {
        OperationDescriptor op;
        op.name = QStringLiteral("notebooks.rename");
        op.summary = QStringLiteral("Rename a notebook.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["notebookId","name"],
"properties":{"notebookId":{"type":"string","minLength":1,"maxLength":128},"name":{"type":"string","minLength":1,"maxLength":1024}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["notebookId","name","durability"],
"properties":{"notebookId":{"type":"string"},"name":{"type":"string"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = notebooksRename(ctx, p.value(QStringLiteral("notebookId")).toString(), p.value(QStringLiteral("name")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("notebookId"), r.unwrap().notebookId},
                                                                          {QStringLiteral("name"), r.unwrap().name}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.rename");
        op.summary = QStringLiteral("Rename a page.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","title"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},"title":{"type":"string","minLength":1,"maxLength":1024}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","title","durability"],
"properties":{"pageId":{"type":"string"},"title":{"type":"string"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = pagesRename(ctx, p.value(QStringLiteral("pageId")).toString(), p.value(QStringLiteral("title")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                                          {QStringLiteral("title"), r.unwrap().title}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.setMarkdown");
        op.summary = QStringLiteral("Replace a page's full Markdown content.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","expectedRevision","markdown"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},
 "expectedRevision":{"type":"string","minLength":1,"maxLength":128},
 "markdown":{"type":"string"},
 "flush":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","revision","durability"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            SetMarkdownArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.markdown = p.value(QStringLiteral("markdown")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            const auto r = pagesSetMarkdown(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("revision"), r.unwrap().revision},
                                                          {QStringLiteral("durability"), r.unwrap().durability}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.open");
        op.summary = QStringLiteral("Navigate the Zinc window to a page, optionally in a new tab.");
        op.capability = capability::kUiNavigate;
        op.requiresUi = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},"newTab":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","opened"],
"properties":{"pageId":{"type":"string"},"opened":{"const":true}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            OpenPageArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.newTab = p.value(QStringLiteral("newTab")).toBool(false);
            const auto r = pagesOpen(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("opened"), r.unwrap().opened}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("blocks.list");
        op.summary = QStringLiteral("List a page's blocks with ephemeral handles for targeted edits.");
        op.capability = capability::kDocumentRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128}}})JSON");
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["pageId","revision","blocks"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},
 "blocks":{"type":"array","items":{"$ref":"#/$defs/BlockItem"}}})JSON"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = blocksList(ctx, p.value(QStringLiteral("pageId")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            QJsonArray blocks;
            for (const auto& b : r.unwrap().blocks) {
                QJsonObject obj{{QStringLiteral("handle"), b.handle}, {QStringLiteral("type"), b.type}};
                if (b.text) obj.insert(QStringLiteral("text"), *b.text);
                if (b.language) obj.insert(QStringLiteral("language"), *b.language);
                if (b.headingLevel) obj.insert(QStringLiteral("headingLevel"), *b.headingLevel);
                if (b.checked) obj.insert(QStringLiteral("checked"), *b.checked);
                if (b.collapsed) obj.insert(QStringLiteral("collapsed"), *b.collapsed);
                if (b.depth) obj.insert(QStringLiteral("depth"), *b.depth);
                blocks.append(std::move(obj));
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("revision"), r.unwrap().revision},
                                                          {QStringLiteral("blocks"), blocks}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("blocks.update");
        op.summary = QStringLiteral("Replace a single block's type and content in place.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.params = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["pageId","handle","expectedRevision","block"],
"properties":{
 "pageId":{"type":"string","minLength":1,"maxLength":128},
 "handle":{"type":"string","minLength":1,"maxLength":128},
 "expectedRevision":{"type":"string","minLength":1,"maxLength":128},
 "block":{"$ref":"#/$defs/Block"},
 "flush":{"type":"boolean"}})JSON"));
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","revision","durability","handle","type"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},"durability":{"enum":["accepted","persisted"]},
 "handle":{"type":"string"},"type":{"enum":["paragraph","code","heading","todo","quote","divider"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            UpdateBlockArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.handle = p.value(QStringLiteral("handle")).toString();
            args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            args.block = blockSpecFromJson(p.value(QStringLiteral("block")).toObject());
            const auto r = blocksUpdate(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("revision"), r.unwrap().revision},
                                                          {QStringLiteral("durability"), r.unwrap().durability},
                                                          {QStringLiteral("handle"), r.unwrap().handle},
                                                          {QStringLiteral("type"), r.unwrap().type}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("blocks.delete");
        op.summary = QStringLiteral("Delete a block from a page.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","handle","expectedRevision"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},
 "handle":{"type":"string","minLength":1,"maxLength":128},
 "expectedRevision":{"type":"string","minLength":1,"maxLength":128},
 "flush":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","revision","durability","deleted"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},"durability":{"enum":["accepted","persisted"]},
 "deleted":{"const":true}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            DeleteBlockArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.handle = p.value(QStringLiteral("handle")).toString();
            args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            const auto r = blocksDelete(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("revision"), r.unwrap().revision},
                                                          {QStringLiteral("durability"), r.unwrap().durability},
                                                          {QStringLiteral("deleted"), r.unwrap().deleted}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("blocks.move");
        op.summary = QStringLiteral("Move a block before or after another block in the same page.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","handle","position","targetHandle","expectedRevision"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},
 "handle":{"type":"string","minLength":1,"maxLength":128},
 "position":{"enum":["before","after"]},
 "targetHandle":{"type":"string","minLength":1,"maxLength":128},
 "expectedRevision":{"type":"string","minLength":1,"maxLength":128},
 "flush":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","revision","durability","handle"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},"durability":{"enum":["accepted","persisted"]},
 "handle":{"type":"string"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            MoveBlockArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.handle = p.value(QStringLiteral("handle")).toString();
            args.position = p.value(QStringLiteral("position")).toString();
            args.targetHandle = p.value(QStringLiteral("targetHandle")).toString();
            args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            const auto r = blocksMove(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                          {QStringLiteral("revision"), r.unwrap().revision},
                                                          {QStringLiteral("durability"), r.unwrap().durability},
                                                          {QStringLiteral("handle"), r.unwrap().handle}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("notebooks.list");
        op.summary = QStringLiteral("List notebooks with their non-trashed page counts.");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,
"properties":{"limit":{"type":"integer","minimum":1,"maximum":200},"offset":{"type":"integer","minimum":0}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["notebooks","total","limit","offset","hasMore"],
"properties":{"notebooks":{"type":"array","items":{"type":"object","additionalProperties":false,
  "required":["notebookId","name","pageCount"],
  "properties":{"notebookId":{"type":"string"},"name":{"type":"string"},"pageCount":{"type":"integer","minimum":0}}}},
 "total":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1},"offset":{"type":"integer","minimum":0},"hasMore":{"type":"boolean"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            ListNotebooksArgs args;
            args.limit = p.value(QStringLiteral("limit")).toInt(50);
            args.offset = p.value(QStringLiteral("offset")).toInt(0);
            const auto r = notebooksList(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray notebooks;
            for (const auto& nb : v.notebooks) {
                notebooks.append(QJsonObject{{QStringLiteral("notebookId"), nb.notebookId},
                                             {QStringLiteral("name"), nb.name},
                                             {QStringLiteral("pageCount"), nb.pageCount}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("notebooks"), notebooks},
                                                          {QStringLiteral("total"), v.total},
                                                          {QStringLiteral("limit"), v.limit},
                                                          {QStringLiteral("offset"), v.offset},
                                                          {QStringLiteral("hasMore"), v.hasMore}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.list");
        op.summary = QStringLiteral("List non-trashed pages with optional notebook, parent, or loose filters.");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,
"properties":{"notebookId":{"type":"string","minLength":1,"maxLength":128},
 "parentPageId":{"type":"string","minLength":1,"maxLength":128},
 "loose":{"type":"boolean"},
 "limit":{"type":"integer","minimum":1,"maximum":200},
 "offset":{"type":"integer","minimum":0}}})JSON");
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["pages","total","limit","offset","hasMore"],
"properties":{"pages":{"type":"array","items":{"$ref":"#/$defs/PageSummary"}},
 "total":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1},"offset":{"type":"integer","minimum":0},"hasMore":{"type":"boolean"}})JSON"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            ListPagesArgs args;
            args.notebookId = p.value(QStringLiteral("notebookId")).toString();
            args.parentPageId = p.value(QStringLiteral("parentPageId")).toString();
            args.loose = p.value(QStringLiteral("loose")).toBool(false);
            args.limit = p.value(QStringLiteral("limit")).toInt(50);
            args.offset = p.value(QStringLiteral("offset")).toInt(0);
            const auto r = pagesList(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray pages;
            for (const auto& row : v.pages) {
                pages.append(QJsonObject{{QStringLiteral("pageId"), row.pageId},
                                         {QStringLiteral("title"), row.title},
                                         {QStringLiteral("notebookId"), nullableString(row.notebookId)},
                                         {QStringLiteral("parentId"), nullableString(row.parentId)},
                                         {QStringLiteral("depth"), row.depth},
                                         {QStringLiteral("kind"), pageKindString(row.kind)},
                                         {QStringLiteral("readOnly"), row.readOnly},
                                         {QStringLiteral("createdAt"), nullableString(row.createdAt)},
                                         {QStringLiteral("updatedAt"), nullableString(row.updatedAt)}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pages"), pages},
                                                          {QStringLiteral("total"), v.total},
                                                          {QStringLiteral("limit"), v.limit},
                                                          {QStringLiteral("offset"), v.offset},
                                                          {QStringLiteral("hasMore"), v.hasMore}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.search");
        op.summary = QStringLiteral("Search saved page titles and Markdown content.");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["query"],
"properties":{"query":{"type":"string","minLength":1,"maxLength":512},
 "limit":{"type":"integer","minimum":1,"maximum":200},
 "offset":{"type":"integer","minimum":0}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["query","scope","results","total","hasMore"],
"properties":{"query":{"type":"string"},"scope":{"const":"saved"},
 "results":{"type":"array","items":{"type":"object","additionalProperties":false,
  "required":["pageId","pageTitle","blockIndex","snippet","rank"],
  "properties":{"pageId":{"type":"string"},"pageTitle":{"type":"string"},"blockIndex":{"type":"integer"},
   "snippet":{"type":"string"},"rank":{"type":"number"}}}},
 "total":{"type":"integer","minimum":0},"hasMore":{"type":"boolean"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            SearchPagesArgs args;
            args.query = p.value(QStringLiteral("query")).toString();
            args.limit = p.value(QStringLiteral("limit")).toInt(50);
            args.offset = p.value(QStringLiteral("offset")).toInt(0);
            const auto r = pagesSearch(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray results;
            for (const auto& hit : v.results) {
                results.append(QJsonObject{{QStringLiteral("pageId"), hit.pageId},
                                           {QStringLiteral("pageTitle"), hit.pageTitle},
                                           {QStringLiteral("blockIndex"), hit.blockIndex},
                                           {QStringLiteral("snippet"), hit.snippet},
                                           {QStringLiteral("rank"), hit.rank}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("query"), v.query},
                                                          {QStringLiteral("scope"), v.scope},
                                                          {QStringLiteral("results"), results},
                                                          {QStringLiteral("total"), v.total},
                                                          {QStringLiteral("hasMore"), v.hasMore}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.move");
        op.summary = QStringLiteral("Move a page and its subtree to a notebook, under a parent page, or to loose notes.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},
 "notebookId":{"type":"string","minLength":1,"maxLength":128},
 "parentPageId":{"type":"string","minLength":1,"maxLength":128},
 "loose":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","notebookId","parentId","depth","durability"],
"properties":{"pageId":{"type":"string"},"notebookId":{"type":["string","null"]},"parentId":{"type":["string","null"]},
 "depth":{"type":"integer","minimum":0},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            MovePageArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.notebookId = p.value(QStringLiteral("notebookId")).toString();
            args.parentPageId = p.value(QStringLiteral("parentPageId")).toString();
            args.loose = p.value(QStringLiteral("loose")).toBool(false);
            const auto r = pagesMove(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("pageId"), v.pageId},
                                                                          {QStringLiteral("notebookId"), nullableString(v.notebookId)},
                                                                          {QStringLiteral("parentId"), nullableString(v.parentId)},
                                                                          {QStringLiteral("depth"), v.depth}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("trash.list");
        op.summary = QStringLiteral("List root pages currently in Trash.");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,
"properties":{"limit":{"type":"integer","minimum":1,"maximum":200},"offset":{"type":"integer","minimum":0}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["items","total","limit","offset","hasMore"],
"properties":{"items":{"type":"array","items":{"type":"object","additionalProperties":false,
  "required":["pageId","title","icon","notebookId","parentId","trashedAt","pageCount"],
  "properties":{"pageId":{"type":"string"},"title":{"type":"string"},"icon":{"type":"string"},
   "notebookId":{"type":["string","null"]},"parentId":{"type":["string","null"]},
   "trashedAt":{"type":"string"},"pageCount":{"type":"integer","minimum":1}}}},
 "total":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1},"offset":{"type":"integer","minimum":0},"hasMore":{"type":"boolean"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            ListTrashArgs args;
            args.limit = p.value(QStringLiteral("limit")).toInt(50);
            args.offset = p.value(QStringLiteral("offset")).toInt(0);
            const auto r = trashList(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray items;
            for (const auto& item : v.items) {
                items.append(QJsonObject{{QStringLiteral("pageId"), item.pageId},
                                         {QStringLiteral("title"), item.title},
                                         {QStringLiteral("icon"), item.icon},
                                         {QStringLiteral("notebookId"), nullableString(item.notebookId)},
                                         {QStringLiteral("parentId"), nullableString(item.parentId)},
                                         {QStringLiteral("trashedAt"), item.trashedAt},
                                         {QStringLiteral("pageCount"), item.pageCount}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("items"), items},
                                                          {QStringLiteral("total"), v.total},
                                                          {QStringLiteral("limit"), v.limit},
                                                          {QStringLiteral("offset"), v.offset},
                                                          {QStringLiteral("hasMore"), v.hasMore}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("trash.restore");
        op.summary = QStringLiteral("Restore a trashed page and its subtree back to the workspace.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","restored","durability"],
"properties":{"pageId":{"type":"string"},"restored":{"const":true},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = trashRestore(ctx, p.value(QStringLiteral("pageId")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("pageId"), r.unwrap().pageId},
                                                                          {QStringLiteral("restored"), r.unwrap().restored}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("documents.edit");
        op.summary = QStringLiteral("Atomically apply a batch of block operations to one page as a single undo step.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.params = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["pageId","expectedRevision","operations"],
"properties":{
 "pageId":{"type":"string","minLength":1,"maxLength":128},
 "expectedRevision":{"type":"string","minLength":1,"maxLength":128},
 "flush":{"type":"boolean"},
 "operations":{"type":"array","minItems":1,"maxItems":64,"items":{"oneOf":[
   {"type":"object","additionalProperties":false,"required":["op","handle","blocks"],
    "properties":{"op":{"const":"insertAfter"},"handle":{"type":"string","minLength":1,"maxLength":128},
     "blocks":{"type":"array","minItems":1,"items":{"$ref":"#/$defs/Block"}}}},
   {"type":"object","additionalProperties":false,"required":["op","handle","block"],
    "properties":{"op":{"const":"update"},"handle":{"type":"string","minLength":1,"maxLength":128},
     "block":{"$ref":"#/$defs/Block"}}},
   {"type":"object","additionalProperties":false,"required":["op","handle"],
    "properties":{"op":{"const":"delete"},"handle":{"type":"string","minLength":1,"maxLength":128}}},
   {"type":"object","additionalProperties":false,"required":["op","handle","position","targetHandle"],
    "properties":{"op":{"const":"move"},"handle":{"type":"string","minLength":1,"maxLength":128},
     "position":{"enum":["before","after"]},"targetHandle":{"type":"string","minLength":1,"maxLength":128}}}]}}})JSON"));
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","revision","durability","appliedCount","inserted"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},"durability":{"enum":["accepted","persisted"]},
 "appliedCount":{"type":"integer","minimum":1},
 "inserted":{"type":"array","items":{"type":"object","additionalProperties":false,"required":["handle","type"],
  "properties":{"handle":{"type":"string"},"type":{"enum":["paragraph","code","heading","todo","quote","divider"]}}}}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            DocumentsEditArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.expectedRevision = p.value(QStringLiteral("expectedRevision")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            for (const auto& entry : p.value(QStringLiteral("operations")).toArray()) {
                const auto obj = entry.toObject();
                const auto kindStr = obj.value(QStringLiteral("op")).toString();
                DocumentEditStep step;
                step.handle = obj.value(QStringLiteral("handle")).toString();
                if (kindStr == QLatin1String("insertAfter")) {
                    step.kind = DocumentEditStep::Kind::InsertAfter;
                    for (const auto& b : obj.value(QStringLiteral("blocks")).toArray()) {
                        step.blocks.append(blockSpecFromJson(b.toObject()));
                    }
                } else if (kindStr == QLatin1String("update")) {
                    step.kind = DocumentEditStep::Kind::Update;
                    step.block = blockSpecFromJson(obj.value(QStringLiteral("block")).toObject());
                } else if (kindStr == QLatin1String("delete")) {
                    step.kind = DocumentEditStep::Kind::Delete;
                } else if (kindStr == QLatin1String("move")) {
                    step.kind = DocumentEditStep::Kind::Move;
                    step.position = obj.value(QStringLiteral("position")).toString();
                    step.targetHandle = obj.value(QStringLiteral("targetHandle")).toString();
                }
                args.operations.append(std::move(step));
            }
            const auto r = documentsEdit(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray inserted;
            for (const auto& b : v.inserted) {
                inserted.append(QJsonObject{{QStringLiteral("handle"), b.handle}, {QStringLiteral("type"), b.type}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{{QStringLiteral("pageId"), v.pageId},
                                                          {QStringLiteral("revision"), v.revision},
                                                          {QStringLiteral("durability"), v.durability},
                                                          {QStringLiteral("appliedCount"), v.appliedCount},
                                                          {QStringLiteral("inserted"), inserted}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("selection.get");
        op.summary = QStringLiteral("Read the editor selection snapshot captured when the caller started.");
        op.capability = capability::kContextRead;
        op.requiresOrigin = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"properties":{}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,
"required":["workspace","pageId","blockHandle","text","start","end","editable"],
"properties":{"workspace":{"type":"string"},"pageId":{"type":"string"},
 "blockHandle":{"type":["string","null"]},"text":{"type":"string"},
 "start":{"type":"integer","minimum":0},"end":{"type":"integer","minimum":0},
 "editable":{"type":"boolean"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject&) {
            const auto r = selectionGet(ctx);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("workspace"), v.workspace},
                {QStringLiteral("pageId"), v.pageId},
                {QStringLiteral("blockHandle"), nullableString(v.blockHandle)},
                {QStringLiteral("text"), v.text},
                {QStringLiteral("start"), v.start},
                {QStringLiteral("end"), v.end},
                {QStringLiteral("editable"), v.editable}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("selection.replace");
        op.summary = QStringLiteral("Replace the captured editor selection range in one undo step without stealing focus.");
        op.capability = capability::kDocumentWrite;
        op.mutates = true;
        op.requiresOrigin = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["text"],
"properties":{"text":{"type":"string"},"flush":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","revision","durability","replaced"],
"properties":{"pageId":{"type":"string"},"revision":{"type":"string"},
 "durability":{"enum":["accepted","persisted"]},"replaced":{"const":true}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            ReplaceSelectionArgs args;
            args.text = p.value(QStringLiteral("text")).toString();
            args.flush = p.value(QStringLiteral("flush")).toBool(false);
            const auto r = selectionReplace(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("pageId"), v.pageId},
                {QStringLiteral("revision"), v.revision},
                {QStringLiteral("durability"), v.durability},
                {QStringLiteral("replaced"), v.replaced}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("journal.daily");
        op.summary = QStringLiteral("Look up the daily journal page for an ISO date (yyyy-MM-dd).");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["date"],
"properties":{"date":{"type":"string","minLength":1,"maxLength":32}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["date","exists","pageId","pattern"],
"properties":{"date":{"type":"string"},"exists":{"type":"boolean"},"pageId":{"type":["string","null"]},"pattern":{"type":"string"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = journalDaily(ctx, p.value(QStringLiteral("date")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("date"), v.date},
                {QStringLiteral("exists"), v.exists},
                {QStringLiteral("pageId"), nullableString(v.pageId)},
                {QStringLiteral("pattern"), v.pattern}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("journal.ensureDaily");
        op.summary = QStringLiteral("Ensure the daily journal page exists for an ISO date (yyyy-MM-dd).");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["date"],
"properties":{"date":{"type":"string","minLength":1,"maxLength":32}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["date","pageId","created","durability"],
"properties":{"date":{"type":"string"},"pageId":{"type":"string"},"created":{"type":"boolean"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = journalEnsureDaily(ctx, p.value(QStringLiteral("date")).toString());
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{
                {QStringLiteral("date"), v.date},
                {QStringLiteral("pageId"), v.pageId},
                {QStringLiteral("created"), v.created}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("templates.list");
        op.summary = QStringLiteral("List user template pages in the Templates notebook.");
        op.capability = capability::kWorkspaceRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,
"properties":{"limit":{"type":"integer","minimum":1,"maximum":200},"offset":{"type":"integer","minimum":0}}})JSON");
        op.result = schemaWithDefs(QStringLiteral(R"JSON(
"type":"object","additionalProperties":false,"required":["templates","total","limit","offset","hasMore"],
"properties":{"templates":{"type":"array","items":{"$ref":"#/$defs/PageSummary"}},
 "total":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1},"offset":{"type":"integer","minimum":0},"hasMore":{"type":"boolean"}})JSON"));
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            ListTemplatesArgs args;
            args.limit = p.value(QStringLiteral("limit")).toInt(50);
            args.offset = p.value(QStringLiteral("offset")).toInt(0);
            const auto r = templatesList(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray templates;
            for (const auto& row : v.templates) templates.append(pageSummaryToJson(row));
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("templates"), templates},
                {QStringLiteral("total"), v.total},
                {QStringLiteral("limit"), v.limit},
                {QStringLiteral("offset"), v.offset},
                {QStringLiteral("hasMore"), v.hasMore}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.createFromTemplate");
        op.summary = QStringLiteral("Create a new page cloned from a template page, with optional macro expansion.");
        op.capability = capability::kWorkspaceWrite;
        op.mutates = true;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["templatePageId"],
"properties":{"templatePageId":{"type":"string","minLength":1,"maxLength":128},
 "title":{"type":"string","minLength":1,"maxLength":1024},
 "notebookId":{"type":"string","minLength":1,"maxLength":128},
 "parentPageId":{"type":"string","minLength":1,"maxLength":128},
 "loose":{"type":"boolean"},
 "expandMacros":{"type":"boolean"}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","durability"],
"properties":{"pageId":{"type":"string"},"durability":{"enum":["accepted","persisted"]}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            CreateFromTemplateArgs args;
            args.templatePageId = p.value(QStringLiteral("templatePageId")).toString();
            args.title = p.value(QStringLiteral("title")).toString();
            args.notebookId = p.value(QStringLiteral("notebookId")).toString();
            args.parentPageId = p.value(QStringLiteral("parentPageId")).toString();
            args.loose = p.value(QStringLiteral("loose")).toBool(false);
            args.expandMacros = p.value(QStringLiteral("expandMacros")).toBool(false);
            const auto r = pagesCreateFromTemplate(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            return ApiResult<QJsonObject>::ok(withDurability(QJsonObject{{QStringLiteral("pageId"), r.unwrap()}}));
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.history.list");
        op.summary = QStringLiteral("List recorded history snapshots for a page.");
        op.capability = capability::kDocumentRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},
 "limit":{"type":"integer","minimum":1,"maximum":200},
 "offset":{"type":"integer","minimum":0}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","entries","total","limit","offset","hasMore"],
"properties":{"pageId":{"type":"string"},
 "entries":{"type":"array","items":{"type":"object","additionalProperties":false,
  "required":["id","groupId","recordedAt","startedAt","changeCount","title"],
  "properties":{"id":{"type":"integer","minimum":0},"groupId":{"type":"string"},"recordedAt":{"type":"integer"},
   "startedAt":{"type":"integer"},"changeCount":{"type":"integer","minimum":0},"title":{"type":"string"}}}},
 "total":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1},"offset":{"type":"integer","minimum":0},"hasMore":{"type":"boolean"}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            ListPageHistoryArgs args;
            args.pageId = p.value(QStringLiteral("pageId")).toString();
            args.limit = p.value(QStringLiteral("limit")).toInt(50);
            args.offset = p.value(QStringLiteral("offset")).toInt(0);
            const auto r = pagesHistoryList(ctx, args);
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            QJsonArray entries;
            for (const auto& e : v.entries) {
                entries.append(QJsonObject{
                    {QStringLiteral("id"), e.id},
                    {QStringLiteral("groupId"), e.groupId},
                    {QStringLiteral("recordedAt"), e.recordedAt},
                    {QStringLiteral("startedAt"), e.startedAt},
                    {QStringLiteral("changeCount"), e.changeCount},
                    {QStringLiteral("title"), e.title}});
            }
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("pageId"), v.pageId},
                {QStringLiteral("entries"), entries},
                {QStringLiteral("total"), v.total},
                {QStringLiteral("limit"), v.limit},
                {QStringLiteral("offset"), v.offset},
                {QStringLiteral("hasMore"), v.hasMore}});
        };
        registry.add(std::move(op));
    }
    {
        OperationDescriptor op;
        op.name = QStringLiteral("pages.history.get");
        op.summary = QStringLiteral("Read a single page history snapshot including its Markdown and previous state.");
        op.capability = capability::kDocumentRead;
        op.params = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","entryId"],
"properties":{"pageId":{"type":"string","minLength":1,"maxLength":128},"entryId":{"type":"integer","minimum":0}}})JSON");
        op.result = parseSchema(R"JSON({"type":"object","additionalProperties":false,"required":["pageId","entry"],
"properties":{"pageId":{"type":"string"},
 "entry":{"type":"object","additionalProperties":false,
  "required":["id","groupId","recordedAt","startedAt","changeCount","title","markdown","previousTitle","previousMarkdown"],
  "properties":{"id":{"type":"integer","minimum":0},"groupId":{"type":"string"},"recordedAt":{"type":"integer"},
   "startedAt":{"type":"integer"},"changeCount":{"type":"integer","minimum":0},"title":{"type":"string"},
   "markdown":{"type":"string"},"previousTitle":{"type":"string"},"previousMarkdown":{"type":"string"}}}}})JSON");
        op.handler = [](const ExecutionContext& ctx, const QJsonObject& p) {
            const auto r = pagesHistoryGet(ctx, p.value(QStringLiteral("pageId")).toString(),
                                           p.value(QStringLiteral("entryId")).toInteger(-1));
            if (r.is_err()) return ApiResult<QJsonObject>::err(r.unwrap_err());
            const auto& v = r.unwrap();
            const auto& e = v.entry;
            return ApiResult<QJsonObject>::ok(QJsonObject{
                {QStringLiteral("pageId"), v.pageId},
                {QStringLiteral("entry"), QJsonObject{
                    {QStringLiteral("id"), e.id},
                    {QStringLiteral("groupId"), e.groupId},
                    {QStringLiteral("recordedAt"), e.recordedAt},
                    {QStringLiteral("startedAt"), e.startedAt},
                    {QStringLiteral("changeCount"), e.changeCount},
                    {QStringLiteral("title"), e.title},
                    {QStringLiteral("markdown"), e.markdown},
                    {QStringLiteral("previousTitle"), e.previousTitle},
                    {QStringLiteral("previousMarkdown"), e.previousMarkdown}}}});
        };
        registry.add(std::move(op));
    }
    return registry;
}

} // namespace zinc::application
