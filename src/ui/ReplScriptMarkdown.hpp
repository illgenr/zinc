#pragma once

#include <QString>

namespace zinc::ui {

// A saved REPL script is a page whose Markdown holds one fenced code block: the info string is the
// cell's fence (zinc-repl, zinc-repl-gambit, zinc-repl:<package>/<provider>) and the body is the
// script. Opening such a page in the editor therefore shows a runnable cell.

struct ReplScriptDocument {
    bool hasFence = false;  // false: `text` is the whole Markdown and `fence` is empty
    QString fence;
    QString text;
};

// The page Markdown for `text` as the cell `fence` (a backtick run longer than any inside `text`).
QString buildReplScriptMarkdown(const QString& fence, const QString& text);

// Inverse of buildReplScriptMarkdown: the first fenced code block of `markdown` (any info string).
// Markdown without a fenced block is returned whole, with hasFence false.
ReplScriptDocument parseReplScriptMarkdown(const QString& markdown);

}  // namespace zinc::ui
