#pragma once

// Byte-preserving insertion of blocks into Markdown text (docs/application-api-ownership.md 6.2).
// Shared by the Markdown editor endpoint (which applies the splice as one text-document edit) and by
// the headless adapter (which saves the new text). The placement is only trusted after the result is
// parsed again: the other blocks must be unchanged and the new ones must read back as requested;
// otherwise the plan is `unsupported-operation` and the document is left alone.

#include <QList>
#include <QString>
#include <QVariantMap>

#include "application/ApiError.hpp"
#include "application/DocumentAdapter.hpp"

namespace zinc::ui {

struct MarkdownInsertPlan {
    qsizetype position = 0;     // insert `text` here; no other byte of the document changes
    QString text;
    QString newMarkdown;        // the document after the splice
    int firstNewOrdinal = 0;    // ordinal of the first inserted block in the new text
};

struct MarkdownEditPlan {
    qsizetype removeStart = 0;  // replace [removeStart, removeEnd) with `insertText`
    qsizetype removeEnd = 0;
    QString insertText;
    QString newMarkdown;        // the document after the edit
    int resultOrdinal = -1;     // updated ordinal of the target/moved block, or -1 for delete
};

struct MarkdownBatchPlan {
    qsizetype removeStart = 0;
    qsizetype removeEnd = 0;
    QString insertText;
    QString newMarkdown;
    QList<QPair<int, QString>> insertedOrdinals;  // (final ordinal, blockType) in insertion order
};

// `afterOrdinal` indexes the blocks of MarkdownBlocks::parseWithSpans(markdown).
[[nodiscard]] application::ApiResult<MarkdownInsertPlan> planMarkdownInsert(const QString& markdown, int afterOrdinal,
                                                                           const QList<application::BlockSpec>& blocks);

[[nodiscard]] application::ApiResult<MarkdownEditPlan> planMarkdownUpdate(const QString& markdown, int ordinal,
                                                                          const application::BlockSpec& block);

[[nodiscard]] application::ApiResult<MarkdownEditPlan> planMarkdownDelete(const QString& markdown, int ordinal);

[[nodiscard]] application::ApiResult<MarkdownEditPlan> planMarkdownMove(const QString& markdown, int fromOrdinal,
                                                                        int targetOrdinal, bool before);

// Applies a sequence of batch steps to a working copy of `markdown`, tracking initial block ordinals
// across inserts/moves/deletes. Fails without modifying anything if any step targets a missing/deleted
// block or cannot round-trip cleanly.
[[nodiscard]] application::ApiResult<MarkdownBatchPlan> planMarkdownBatch(const QString& markdown,
                                                                          const QList<application::DocumentEditStep>& steps);

// Converts a block row map (from BlockModel::get or MarkdownBlocks::parseWithSpans) into a BlockItem.
[[nodiscard]] application::BlockItem blockItemFromMap(const QVariantMap& map, const QString& handle);

// Number of blocks in the text (parseWithSpans).
[[nodiscard]] int markdownBlockCount(const QString& markdown);

} // namespace zinc::ui
