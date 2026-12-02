#pragma once

// The typed operations of the application service (docs/application-api.md section 12) and the
// registry that exposes them as JSON operations. Adapters call either the typed functions (the
// legacy CLI and the developer console, which keep their own presentation and historical messages)
// or the registry through the Dispatcher (zinc api, IPC, Scheme). Pure over the storage seams.

#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

#include "application/ApiError.hpp"
#include "application/ExecutionContext.hpp"
#include "application/Operation.hpp"

namespace zinc::application {

// ---- tree.get ------------------------------------------------------------------------------

struct TreeNode {
    QString pageId;
    QString title;
    QString icon;
    bool readOnly = false;
    QList<TreeNode> children;
};

struct NotebookTree {
    QString notebookId;
    QString name;
    QList<TreeNode> pages;
};

struct TreeResult {
    QList<NotebookTree> notebooks;
    std::optional<QList<TreeNode>> loose;  // absent when excluded or no page is loose
};

// Pure. Rules of `zinc list`: notebooks and pages in input order; a root is a page with no parent or
// whose parent is not in the same notebook; a parent cycle stops after the repeated node; pages naming
// an unlisted notebook are omitted.
[[nodiscard]] TreeResult buildTree(const QList<NotebookRow>& notebooks, const QList<PageRow>& pages, bool includeLoose);

struct TreeGetArgs {
    bool includeLoose = true;
};
// Client side: the inverse of the `tree.get` result encoding (nullopt when malformed).
[[nodiscard]] std::optional<TreeResult> treeFromJson(const QJsonObject& result);
[[nodiscard]] ApiResult<TreeResult> treeGet(const ExecutionContext& ctx, const TreeGetArgs& args);

// ---- pages.get / pages.export ----------------------------------------------------------------

struct PageSelector {
    QString pageId;  // exactly one of pageId / title (after trimming)
    QString title;
};

struct PageInfo {
    PageRecord record;
    QString revision;
};

struct PageReadResult {
    PageInfo page;
    QString markdown;
};

struct ExportArgs {
    PageSelector selector;
    QString format = QStringLiteral("markdown");  // "markdown" | "html"
};

struct ExportResult {
    QString pageId;
    QString format;
    QString content;
    QString revision;
};

[[nodiscard]] ApiResult<PageReadResult> pagesGet(const ExecutionContext& ctx, const PageSelector& selector);
[[nodiscard]] ApiResult<ExportResult> pagesExport(const ExecutionContext& ctx, const ExportArgs& args);

// ---- notebooks and pages ---------------------------------------------------------------------

struct CreatePageArgs {
    QString title;
    QString notebookId;
    bool loose = false;
    QString parentPageId;
};

[[nodiscard]] ApiResult<QString> notebooksCreate(const ExecutionContext& ctx, const QString& name);
struct RenameNotebookResult {
    QString notebookId;
    QString name;
};
[[nodiscard]] ApiResult<RenameNotebookResult> notebooksRename(const ExecutionContext& ctx, const QString& notebookId, const QString& name);
// Returns the trimmed notebook id.
[[nodiscard]] ApiResult<QString> notebooksDelete(const ExecutionContext& ctx, const QString& notebookId, bool deletePages);
[[nodiscard]] ApiResult<QString> pagesCreate(const ExecutionContext& ctx, const CreatePageArgs& args);
struct RenamePageResult {
    QString pageId;
    QString title;
};
[[nodiscard]] ApiResult<RenamePageResult> pagesRename(const ExecutionContext& ctx, const QString& pageId, const QString& title);
// Returns the trimmed page id.
[[nodiscard]] ApiResult<QString> pagesDelete(const ExecutionContext& ctx, const QString& pageId);

struct SetMarkdownArgs {
    QString pageId;
    QString expectedRevision;
    QString markdown;
    bool flush = false;
};

struct SetMarkdownResult {
    QString pageId;
    QString revision;
    QString durability;
};

[[nodiscard]] ApiResult<SetMarkdownResult> pagesSetMarkdown(const ExecutionContext& ctx, const SetMarkdownArgs& args);

struct OpenPageArgs {
    QString pageId;
    bool newTab = false;
};

struct OpenPageResult {
    QString pageId;
    bool opened = true;
};

[[nodiscard]] ApiResult<OpenPageResult> pagesOpen(const ExecutionContext& ctx, const OpenPageArgs& args);

// ---- blocks -----------------------------------------------------------------------------------------

struct ListBlocksResult {
    QString pageId;
    QString revision;
    QList<BlockItem> blocks;
};

[[nodiscard]] ApiResult<ListBlocksResult> blocksList(const ExecutionContext& ctx, const QString& pageId);

struct InsertBlocksArgs {
    QString pageId;                          // required for a block-handle target, optional for the origin
    QString targetKind = QStringLiteral("origin");  // "origin" | "block"
    QString targetHandle;                    // targetKind "block"
    std::optional<QString> expectedRevision;
    QList<BlockSpec> blocks;
    bool flush = false;
};

struct InsertBlocksResult {
    QString pageId;
    QString revision;
    QString durability;
    QList<InsertedBlock> inserted;
};

// Inserts paragraph/code blocks right after the origin block (the caller's cell, `ExecutionContext::origin`)
// or after a block named by a handle from an earlier insert. All or nothing, one undo step, no focus change.
[[nodiscard]] ApiResult<InsertBlocksResult> blocksInsert(const ExecutionContext& ctx, const InsertBlocksArgs& args);

struct UpdateBlockArgs {
    QString pageId;
    QString handle;
    QString expectedRevision;
    BlockSpec block;
    bool flush = false;
};

struct UpdateBlockResult {
    QString pageId;
    QString revision;
    QString durability;
    QString handle;
    QString type;
};

[[nodiscard]] ApiResult<UpdateBlockResult> blocksUpdate(const ExecutionContext& ctx, const UpdateBlockArgs& args);

struct DeleteBlockArgs {
    QString pageId;
    QString handle;
    QString expectedRevision;
    bool flush = false;
};

struct DeleteBlockResult {
    QString pageId;
    QString revision;
    QString durability;
    bool deleted = true;
};

[[nodiscard]] ApiResult<DeleteBlockResult> blocksDelete(const ExecutionContext& ctx, const DeleteBlockArgs& args);

struct MoveBlockArgs {
    QString pageId;
    QString handle;
    QString position;  // "before" | "after"
    QString targetHandle;
    QString expectedRevision;
    bool flush = false;
};

struct MoveBlockResult {
    QString pageId;
    QString revision;
    QString durability;
    QString handle;
};

[[nodiscard]] ApiResult<MoveBlockResult> blocksMove(const ExecutionContext& ctx, const MoveBlockArgs& args);

struct DocumentsEditArgs {
    QString pageId;
    QString expectedRevision;
    QList<DocumentEditStep> operations;
    bool flush = false;
};

struct DocumentsEditResult {
    QString pageId;
    QString revision;
    QString durability;
    int appliedCount = 0;
    QList<InsertedBlock> inserted;
};

[[nodiscard]] ApiResult<DocumentsEditResult> documentsEdit(const ExecutionContext& ctx, const DocumentsEditArgs& args);

// ---- workspace list, search, move and trash (milestone 5 slice 2) ----------------------------

struct ListNotebooksArgs {
    int limit = 50;
    int offset = 0;
};

struct NotebookSummary {
    QString notebookId;
    QString name;
    int pageCount = 0;
};

struct ListNotebooksResult {
    QList<NotebookSummary> notebooks;
    int total = 0;
    int limit = 50;
    int offset = 0;
    bool hasMore = false;
};

[[nodiscard]] ApiResult<ListNotebooksResult> notebooksList(const ExecutionContext& ctx, const ListNotebooksArgs& args);

struct ListPagesArgs {
    QString notebookId;
    QString parentPageId;
    bool loose = false;
    int limit = 50;
    int offset = 0;
};

struct ListPagesResult {
    QList<PageRow> pages;
    int total = 0;
    int limit = 50;
    int offset = 0;
    bool hasMore = false;
};

[[nodiscard]] ApiResult<ListPagesResult> pagesList(const ExecutionContext& ctx, const ListPagesArgs& args);

struct SearchPagesArgs {
    QString query;
    int limit = 50;
    int offset = 0;
};

struct SearchPagesResult {
    QString query;
    QString scope = QStringLiteral("saved");
    QList<SearchHit> results;
    int total = 0;
    bool hasMore = false;
};

[[nodiscard]] ApiResult<SearchPagesResult> pagesSearch(const ExecutionContext& ctx, const SearchPagesArgs& args);

struct MovePageArgs {
    QString pageId;
    QString notebookId;
    QString parentPageId;
    bool loose = false;
};

struct MovePageResult {
    QString pageId;
    QString notebookId;
    QString parentId;
    int depth = 0;
};

[[nodiscard]] ApiResult<MovePageResult> pagesMove(const ExecutionContext& ctx, const MovePageArgs& args);

struct ListTrashArgs {
    int limit = 50;
    int offset = 0;
};

struct ListTrashResult {
    QList<TrashedPageSummary> items;
    int total = 0;
    int limit = 50;
    int offset = 0;
    bool hasMore = false;
};

[[nodiscard]] ApiResult<ListTrashResult> trashList(const ExecutionContext& ctx, const ListTrashArgs& args);

struct RestoreTrashResult {
    QString pageId;
    bool restored = true;
};

[[nodiscard]] ApiResult<RestoreTrashResult> trashRestore(const ExecutionContext& ctx, const QString& pageId);

// ---- selection (milestone 5) -----------------------------------------------------------------

struct SelectionGetResult {
    QString workspace;
    QString pageId;
    QString blockHandle;
    QString text;
    int start = 0;
    int end = 0;
    bool editable = false;
};

[[nodiscard]] ApiResult<SelectionGetResult> selectionGet(const ExecutionContext& ctx);

struct ReplaceSelectionArgs {
    QString text;
    bool flush = false;
};

struct ReplaceSelectionResult {
    QString pageId;
    QString revision;
    QString durability;
    bool replaced = true;
};

[[nodiscard]] ApiResult<ReplaceSelectionResult> selectionReplace(const ExecutionContext& ctx, const ReplaceSelectionArgs& args);

// ---- journal, templates and history (milestone 5 slice 4) ------------------------------------

struct JournalDailyResult {
    QString date;
    bool exists = false;
    QString pageId;
    QString pattern;
};

[[nodiscard]] ApiResult<JournalDailyResult> journalDaily(const ExecutionContext& ctx, const QString& date);

struct JournalEnsureDailyResult {
    QString date;
    QString pageId;
    bool created = false;
};

[[nodiscard]] ApiResult<JournalEnsureDailyResult> journalEnsureDaily(const ExecutionContext& ctx, const QString& date);

struct ListTemplatesArgs {
    int limit = 50;
    int offset = 0;
};

struct ListTemplatesResult {
    QList<PageRow> templates;
    int total = 0;
    int limit = 50;
    int offset = 0;
    bool hasMore = false;
};

[[nodiscard]] ApiResult<ListTemplatesResult> templatesList(const ExecutionContext& ctx, const ListTemplatesArgs& args);

struct CreateFromTemplateArgs {
    QString templatePageId;
    QString title;
    QString notebookId;
    QString parentPageId;
    bool loose = false;
    bool expandMacros = false;
};

[[nodiscard]] ApiResult<QString> pagesCreateFromTemplate(const ExecutionContext& ctx, const CreateFromTemplateArgs& args);

struct ListPageHistoryArgs {
    QString pageId;
    int limit = 50;
    int offset = 0;
};

struct ListPageHistoryResult {
    QString pageId;
    QList<PageHistoryEntry> entries;
    int total = 0;
    int limit = 50;
    int offset = 0;
    bool hasMore = false;
};

[[nodiscard]] ApiResult<ListPageHistoryResult> pagesHistoryList(const ExecutionContext& ctx, const ListPageHistoryArgs& args);

struct GetPageHistoryResult {
    QString pageId;
    PageHistoryEntry entry;
};

[[nodiscard]] ApiResult<GetPageHistoryResult> pagesHistoryGet(const ExecutionContext& ctx, const QString& pageId, qint64 entryId);

// ---- registry --------------------------------------------------------------------------------

// All implemented operations. api.describe advertises exactly this registry.
[[nodiscard]] OperationRegistry makeStandardRegistry();

// Ensures `ctx` grants `capability` (permission-denied otherwise).
[[nodiscard]] std::optional<ApiError> requireCapability(const ExecutionContext& ctx, const QString& capability);

} // namespace zinc::application
