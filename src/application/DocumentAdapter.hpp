#pragma once

// The document seam (docs/application-api-ownership.md sections 3, 6 and 8.1). All reads and
// writes of page CONTENT go through a DocumentAdapter chosen per page by a DocumentAdapterFactory:
// headless (DataStore) today, a live editor endpoint once milestone 1 part B lands. Operations
// never touch DataStore content paths directly.

#include <QJsonObject>
#include <QList>
#include <QString>

#include <memory>
#include <optional>

#include "application/ApiError.hpp"

namespace zinc::application {

enum class DocumentIntent { Read, Write };

struct DocumentSnapshot {
    QString markdown;             // the page's current content (live text when an editor owns it)
    QString revision;             // revisionFor(pageId, markdown)
    bool dirty = false;           // an open editor holds unsaved edits
    QString source = QStringLiteral("saved");  // "saved" or "live"
};

struct BlockSpec {
    QString type;       // "paragraph" | "code" | "heading" | "todo" | "quote" | "divider"
    QString text;
    QString language;   // code only; empty = plain
    int headingLevel = 0;  // heading only: 1..6 (0 = unset)
    bool checked = false;  // todo only
};

struct DocumentEditStep {
    enum class Kind { InsertAfter, Update, Delete, Move };
    Kind kind = Kind::Update;
    QString handle;
    QList<BlockSpec> blocks;  // InsertAfter
    BlockSpec block;          // Update
    QString position;         // Move: "before" | "after"
    QString targetHandle;     // Move
};

struct InsertedBlock {
    QString handle;
    QString type;
};

struct BlockItem {
    QString handle;
    QString type;
    std::optional<QString> text;
    std::optional<QString> language;
    std::optional<int> headingLevel;
    std::optional<bool> checked;
    std::optional<bool> collapsed;
    std::optional<int> depth;
};

struct DocumentBlocks {
    QString revision;
    QList<BlockItem> blocks;
};

// What to do to the document.
struct EditPlan {
    enum class Kind {
        ReplaceMarkdown,
        InsertBlocksAfterOrigin,
        UpdateBlock,
        DeleteBlock,
        MoveBlock,
        BatchEdit,
        ReplaceSelection,
    };
    Kind kind = Kind::ReplaceMarkdown;
    QString markdown;              // ReplaceMarkdown
    QList<BlockSpec> blocks;       // InsertBlocksAfterOrigin
    BlockSpec block;               // UpdateBlock
    QString position;              // MoveBlock: "before" | "after"
    QString targetHandle;          // MoveBlock: destination block handle
    QList<DocumentEditStep> steps; // BatchEdit
    QString anchorId;              // ReplaceSelection: block ID in BlockEditor, empty in MarkdownEditor
    int selectionStart = 0;        // ReplaceSelection: UTF-16 start offset
    int selectionEnd = 0;          // ReplaceSelection: UTF-16 end offset
    QString expectedText;          // ReplaceSelection: captured text at [start, end)
    QString replacementText;       // ReplaceSelection: replacement text
};

struct Precondition {
    std::optional<QString> expectedRevision;  // checked against the document's current revision
    // The block the edit is relative to, supplied by the host or by a block-handle target:
    // {"pageId": ..., "blockHandle": "bh1...."}. Empty for ReplaceMarkdown.
    QJsonObject origin;
};

struct ApplyOptions {
    bool flush = false;  // persist a live document right after the edit (headless edits always persist)
};

struct EditOutcome {
    QString revision;                          // token of the text the document now persists
    QString durability = QStringLiteral("persisted");  // "accepted" | "persisted"
    QList<InsertedBlock> inserted;             // InsertBlocksAfterOrigin, BatchEdit
    QString handle;                            // UpdateBlock, MoveBlock
    QString type;                              // UpdateBlock
    int appliedCount = 0;                      // BatchEdit
};

class DocumentAdapter {
public:
    virtual ~DocumentAdapter() = default;
    [[nodiscard]] virtual QString pageId() const = 0;
    // Current content. File pages and built-in pages are readable.
    [[nodiscard]] virtual ApiResult<DocumentSnapshot> read() = 0;
    // Current blocks with ephemeral handles valid for this adapter's authority.
    [[nodiscard]] virtual ApiResult<DocumentBlocks> listBlocks() = 0;
    // Applies the plan atomically (all or nothing). Errors: not-found, read-only, stale-target
    // (expected revision or origin no longer matches), document-busy, save-failed, unsupported-operation.
    [[nodiscard]] virtual ApiResult<EditOutcome> apply(const EditPlan& plan, const Precondition& precondition,
                                                       const ApplyOptions& options) = 0;
};

// Chooses the authority for a page (zero endpoints: headless; one dirty endpoint: it owns the page;
// competing dirty copies: document-busy) and returns an adapter bound to that page. The live factory
// of part B wraps the headless one.
class DocumentAdapterFactory {
public:
    virtual ~DocumentAdapterFactory() = default;
    [[nodiscard]] virtual ApiResult<std::unique_ptr<DocumentAdapter>> adapterFor(const QString& pageId,
                                                                                 DocumentIntent intent) = 0;
    // Same, preferring the live copy whose registration the caller is bound to (an origin or block
    // handle names it) when several clean copies could take the edit.
    [[nodiscard]] virtual ApiResult<std::unique_ptr<DocumentAdapter>> adapterFor(const QString& pageId, DocumentIntent intent,
                                                                                 const QString& preferredRegistration) {
        Q_UNUSED(preferredRegistration);
        return adapterFor(pageId, intent);
    }
};

} // namespace zinc::application
