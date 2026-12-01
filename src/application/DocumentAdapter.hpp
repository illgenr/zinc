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
    QString type;       // "paragraph" | "code"
    QString text;
    QString language;   // code only; empty = plain
};

struct InsertedBlock {
    QString handle;
    QString type;
};

// What to do to the document. `ReplaceMarkdown` is implemented headlessly; `InsertBlocksAfterOrigin`
// is the version-1 blocks.insert (milestone 3) and is declared so the seam does not change.
struct EditPlan {
    enum class Kind { ReplaceMarkdown, InsertBlocksAfterOrigin };
    Kind kind = Kind::ReplaceMarkdown;
    QString markdown;          // ReplaceMarkdown
    QList<BlockSpec> blocks;   // InsertBlocksAfterOrigin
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
    QList<InsertedBlock> inserted;
};

class DocumentAdapter {
public:
    virtual ~DocumentAdapter() = default;
    [[nodiscard]] virtual QString pageId() const = 0;
    // Current content. File pages and built-in pages are readable.
    [[nodiscard]] virtual ApiResult<DocumentSnapshot> read() = 0;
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
