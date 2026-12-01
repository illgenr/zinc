#pragma once

// Byte-preserving insertion of blocks into Markdown text (docs/application-api-ownership.md 6.2).
// Shared by the Markdown editor endpoint (which applies the splice as one text-document edit) and by
// the headless adapter (which saves the new text). The placement is only trusted after the result is
// parsed again: the other blocks must be unchanged and the new ones must read back as requested;
// otherwise the plan is `unsupported-operation` and the document is left alone.

#include <QList>
#include <QString>

#include "application/ApiError.hpp"
#include "application/DocumentAdapter.hpp"

namespace zinc::ui {

struct MarkdownInsertPlan {
    qsizetype position = 0;     // insert `text` here; no other byte of the document changes
    QString text;
    QString newMarkdown;        // the document after the splice
    int firstNewOrdinal = 0;    // ordinal of the first inserted block in the new text
};

// `afterOrdinal` indexes the blocks of MarkdownBlocks::parseWithSpans(markdown).
[[nodiscard]] application::ApiResult<MarkdownInsertPlan> planMarkdownInsert(const QString& markdown, int afterOrdinal,
                                                                           const QList<application::BlockSpec>& blocks);

// Number of blocks in the text (parseWithSpans).
[[nodiscard]] int markdownBlockCount(const QString& markdown);

} // namespace zinc::ui
