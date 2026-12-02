#pragma once

// Pure document transforms for blocks.insert (docs/application-api.md 12.9, ownership doc 6 and 8).
// No storage and no GUI types: the live adapters and the headless adapter share them.

#include <QList>
#include <QString>

#include <optional>

#include "application/ApiError.hpp"
#include "application/DocumentAdapter.hpp"

namespace zinc::application {

// Validates one block spec: paragraph, code, heading, todo, quote, or divider
// (shared by blocks.insert, blocks.update, and documents.edit).
[[nodiscard]] std::optional<ApiError> validateBlock(const BlockSpec& block,
                                                    const QString& pathPrefix = QStringLiteral("params.block"));

// All-or-nothing validation of a batch before any document is touched: 1 to maxBlocksPerInsert blocks;
// valid types and fields; `zinc-repl*` languages are reserved (invalid-arguments, reason "reserved-language");
// text without unpaired surrogates. Errors carry `details.path` ("params.blocks[i]...") and `details.reason`.
[[nodiscard]] std::optional<ApiError> validateInsertBlocks(const QList<BlockSpec>& blocks);

// All-or-nothing validation of a documents.edit batch before any document is touched: 1 to maxBatchSteps
// operations, total inserted blocks <= maxBlocksPerInsert, valid handles, non-self moves, valid block specs.
[[nodiscard]] std::optional<ApiError> validateBatchSteps(const QList<DocumentEditStep>& steps);

// The backtick fence for a code body: three backticks, or one more than the longest line of the body
// that consists only of backticks (so no body line can close it).
[[nodiscard]] QString codeFenceFor(const QString& text);

// The block as Markdown, exactly as the block editor serializes it: a code block is
// fence + language, the text byte for byte, fence. A paragraph's text is escaped where a line would
// otherwise start another block (heading, quote, list item, rule, fence, HTML comment, table row, image).
[[nodiscard]] QString blockMarkdown(const BlockSpec& block);
[[nodiscard]] QString blocksMarkdown(const QList<BlockSpec>& blocks);  // joined by one blank line

// The content a block row holds for this spec (a code block's exact text, a paragraph's escaped text).
[[nodiscard]] QString blockContent(const BlockSpec& block);

struct Splice {
    qsizetype position = 0;  // insert here
    QString text;            // this text; nothing else in the document changes
};

// Where and what to insert so `inserted` becomes a block of its own right after the block that ends at
// `targetEnd` (one blank line on each side), keeping every other byte. `nextStart` is where the next
// block begins, if any. The caller must re-parse the result and verify it (placement is only proven then).
[[nodiscard]] Splice spliceInsertAfter(const QString& markdown, qsizetype targetEnd, std::optional<qsizetype> nextStart,
                                       const QString& inserted);

} // namespace zinc::application
