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
// Returns the trimmed notebook id.
[[nodiscard]] ApiResult<QString> notebooksDelete(const ExecutionContext& ctx, const QString& notebookId, bool deletePages);
[[nodiscard]] ApiResult<QString> pagesCreate(const ExecutionContext& ctx, const CreatePageArgs& args);
// Returns the trimmed page id.
[[nodiscard]] ApiResult<QString> pagesDelete(const ExecutionContext& ctx, const QString& pageId);

// ---- blocks.insert ----------------------------------------------------------------------------------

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

// ---- registry --------------------------------------------------------------------------------

// All implemented operations: api.describe, tree.get, pages.get, pages.export, notebooks.create,
// notebooks.delete, pages.create, pages.delete, blocks.insert. api.describe advertises exactly this registry.
[[nodiscard]] OperationRegistry makeStandardRegistry();

// Ensures `ctx` grants `capability` (permission-denied otherwise).
[[nodiscard]] std::optional<ApiError> requireCapability(const ExecutionContext& ctx, const QString& capability);

} // namespace zinc::application
