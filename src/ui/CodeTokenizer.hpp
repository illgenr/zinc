#pragma once

// Local token colouring for REPL cells (plan/language-providers.md, milestone 4). Pure: a line at a
// time with the state the previous line ended in, so a QSyntaxHighlighter can colour a document
// without any session, helper or adapter running.
//
//   scheme  comments (`;`, nested `#| |#`, and `#;` with the datum after it, within the line),
//           strings (also across lines), numbers, booleans and characters, quote and quasiquote
//           punctuation, special forms.
//   python  comments, strings (also triple-quoted across lines, with r/b/f/u prefixes), numbers,
//           keywords, True/False/None.

#include <QString>
#include <QStringView>
#include <QVector>

namespace zinc::ui {

enum class TokenKind { Comment, String, Number, Keyword, Constant, Punctuation };

struct CodeToken {
    int start = 0;   // UTF-16 offset in the line
    int length = 0;
    TokenKind kind = TokenKind::Comment;
    bool operator==(const CodeToken&) const = default;
};

// The highlighter languages: "scheme" and "python"; anything else is unknown (no tokens).
bool isHighlightLanguage(const QString& language);

// `stateIn` is the state the previous line ended in (0 at the start of the document); `stateOut`
// receives this line's. The state encodes an open block comment's depth, an open string, or an open
// triple-quoted string, so any line can be coloured from the previous line's state alone.
QVector<CodeToken> tokenizeLine(const QString& language, QStringView line, int stateIn, int* stateOut);

}  // namespace zinc::ui
