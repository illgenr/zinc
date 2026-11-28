#include "ui/CodeTokenizer.hpp"

#include <QRegularExpression>
#include <QSet>

namespace zinc::ui {

namespace {

// Block states. Scheme: 1..N = inside a `#| |#` comment nested N deep; kSchemeString = inside a
// string. Python: kPyTripleSingle / kPyTripleDouble = inside a triple-quoted string.
constexpr int kSchemeString = 100000;
constexpr int kPyTripleSingle = 100001;
constexpr int kPyTripleDouble = 100002;

const QSet<QString>& schemeKeywords() {
    static const QSet<QString> words{
        "define", "lambda", "if", "cond", "case", "else", "and", "or", "not", "when", "unless", "let",
        "let*", "letrec", "letrec*", "let-values", "let*-values", "begin", "do", "set!", "quote",
        "quasiquote", "unquote", "unquote-splicing", "case-lambda", "parameterize", "delay",
        "delay-force", "define-record-type", "define-values", "define-syntax", "let-syntax",
        "letrec-syntax", "syntax-rules", "define-macro", "define-library", "import", "export",
        "guard", "assert", "receive", "let1", "declare", "include", "cond-expand", "=>", "...",
        "define-structure", "define-type", "namespace", "time", "begin0"};
    return words;
}

const QSet<QString>& pythonKeywords() {
    static const QSet<QString> words{
        "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif",
        "else", "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda",
        "nonlocal", "not", "or", "pass", "raise", "return", "try", "while", "with", "yield", "match",
        "case"};
    return words;
}

bool isSchemeDelimiter(QChar c) {
    return c.isSpace() || c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}'
           || c == '"' || c == ';' || c == '\'' || c == '`' || c == ',';
}

bool isNumberText(QStringView atom) {
    static const QRegularExpression decimal(
        QStringLiteral("^[+-]?(\\d+/\\d+|(\\d+\\.?\\d*|\\.\\d+)([eE][+-]?\\d+)?)$"));
    static const QRegularExpression prefixed(QStringLiteral("^#[xXbBoOeEiI][+-]?[0-9a-fA-F./]+$"));
    return decimal.match(atom).hasMatch() || prefixed.match(atom).hasMatch();
}

// The end of the datum starting at `i` (an atom, a string, or a balanced list within the line).
int datumEnd(QStringView line, int i) {
    const int n = static_cast<int>(line.size());
    while (i < n && line[i].isSpace()) {
        ++i;
    }
    if (i >= n) {
        return n;
    }
    if (line[i] == '(' || line[i] == '[') {
        int depth = 0;
        for (; i < n; ++i) {
            if (line[i] == '"') {
                for (++i; i < n && line[i] != '"'; ++i) {
                    if (line[i] == '\\') ++i;
                }
            } else if (line[i] == '(' || line[i] == '[') {
                ++depth;
            } else if (line[i] == ')' || line[i] == ']') {
                if (--depth == 0) {
                    return i + 1;
                }
            }
        }
        return n;
    }
    if (line[i] == '"') {
        for (++i; i < n && line[i] != '"'; ++i) {
            if (line[i] == '\\') ++i;
        }
        return qMin(i + 1, n);
    }
    while (i < n && !isSchemeDelimiter(line[i])) {
        ++i;
    }
    return i;
}

QVector<CodeToken> tokenizeScheme(QStringView line, int stateIn, int* stateOut) {
    QVector<CodeToken> tokens;
    const int n = static_cast<int>(line.size());
    int i = 0;
    int depth = stateIn > 0 && stateIn < kSchemeString ? stateIn : 0;
    bool inString = stateIn == kSchemeString;

    const auto skipString = [&](int from) {  // from is inside a string; returns the index past it
        int j = from;
        while (j < n && line[j] != '"') {
            if (line[j] == '\\') ++j;
            ++j;
        }
        if (j >= n) {
            inString = true;
            return n;
        }
        inString = false;
        return j + 1;
    };

    while (i < n) {
        if (depth > 0) {
            const int begin = i;
            while (i < n && depth > 0) {
                if (line.mid(i, 2) == u"|#") {
                    --depth;
                    i += 2;
                } else if (line.mid(i, 2) == u"#|") {
                    ++depth;
                    i += 2;
                } else {
                    ++i;
                }
            }
            tokens.append({begin, i - begin, TokenKind::Comment});
            continue;
        }
        if (inString) {
            const int begin = i;
            i = skipString(i);
            tokens.append({begin, i - begin, TokenKind::String});
            continue;
        }
        const QChar c = line[i];
        if (c == ';') {
            tokens.append({i, n - i, TokenKind::Comment});
            i = n;
        } else if (c == '"') {
            const int begin = i;
            i = skipString(i + 1);
            tokens.append({begin, i - begin, TokenKind::String});
        } else if (line.mid(i, 2) == u"#|") {
            const int begin = i;
            depth = 1;
            i += 2;
            while (i < n && depth > 0) {
                if (line.mid(i, 2) == u"|#") {
                    --depth;
                    i += 2;
                } else if (line.mid(i, 2) == u"#|") {
                    ++depth;
                    i += 2;
                } else {
                    ++i;
                }
            }
            tokens.append({begin, i - begin, TokenKind::Comment});
        } else if (line.mid(i, 2) == u"#;") {
            const int end = datumEnd(line, i + 2);
            tokens.append({i, end - i, TokenKind::Comment});
            i = end;
        } else if (c == '\'' || c == '`' || c == ',') {
            const int len = (c == ',' && i + 1 < n && line[i + 1] == '@') ? 2 : 1;
            tokens.append({i, len, TokenKind::Punctuation});
            i += len;
        } else if (c.isSpace() || c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
            ++i;
        } else {
            const int begin = i;
            if (c == '#' && i + 1 < n && line[i + 1] == '\\') {
                // A character: #\a, #\space; the char after the backslash is always part of it.
                i += 2;
                if (i < n) ++i;
                while (i < n && !isSchemeDelimiter(line[i])) ++i;
                tokens.append({begin, i - begin, TokenKind::Constant});
                continue;
            }
            while (i < n && !isSchemeDelimiter(line[i])) {
                ++i;
            }
            const QStringView atom = line.mid(begin, i - begin);
            if (atom == u"#t" || atom == u"#f" || atom == u"#true" || atom == u"#false"
                || atom == u"#!eof" || atom == u"#!void" || atom == u"#!default") {
                tokens.append({begin, i - begin, TokenKind::Constant});
            } else if (isNumberText(atom)) {
                tokens.append({begin, i - begin, TokenKind::Number});
            } else if (schemeKeywords().contains(atom.toString())) {
                tokens.append({begin, i - begin, TokenKind::Keyword});
            }
            if (i == begin) {
                ++i;  // a delimiter we do not colour; always advance
            }
        }
    }
    *stateOut = depth > 0 ? depth : (inString ? kSchemeString : 0);
    return tokens;
}

bool isPyIdentStart(QChar c) { return c.isLetter() || c == '_'; }
bool isPyIdent(QChar c) { return c.isLetterOrNumber() || c == '_'; }

QVector<CodeToken> tokenizePython(QStringView line, int stateIn, int* stateOut) {
    QVector<CodeToken> tokens;
    const int n = static_cast<int>(line.size());
    int i = 0;
    int state = stateIn == kPyTripleSingle || stateIn == kPyTripleDouble ? stateIn : 0;

    // Scans a string body from `from`; `quote` is ' or ", `triple` whether it is triple-quoted.
    // Returns the index past it, and sets `open` when the line ended inside it.
    const auto scanString = [&](int from, QChar quote, bool triple, bool* open) {
        int j = from;
        while (j < n) {
            if (line[j] == '\\') {
                j += 2;
                continue;
            }
            if (line[j] == quote) {
                if (!triple) {
                    *open = false;
                    return j + 1;
                }
                if (j + 2 < n && line[j + 1] == quote && line[j + 2] == quote) {
                    *open = false;
                    return j + 3;
                }
            }
            ++j;
        }
        *open = triple;  // a plain string ends at the line's end (an error, but colour it so)
        return n;
    };

    if (state != 0) {
        const QChar quote = state == kPyTripleSingle ? QChar('\'') : QChar('"');
        bool open = true;
        const int end = scanString(0, quote, true, &open);
        tokens.append({0, end, TokenKind::String});
        i = end;
        state = open ? state : 0;
    }
    while (i < n && state == 0) {
        const QChar c = line[i];
        if (c == '#') {
            tokens.append({i, n - i, TokenKind::Comment});
            i = n;
        } else if (c == '"' || c == '\'') {
            const int begin = i;
            const bool triple = i + 2 < n && line[i + 1] == c && line[i + 2] == c;
            bool open = false;
            i = scanString(i + (triple ? 3 : 1), c, triple, &open);
            tokens.append({begin, i - begin, TokenKind::String});
            if (open) {
                state = c == '"' ? kPyTripleDouble : kPyTripleSingle;
            }
        } else if (isPyIdentStart(c)) {
            const int begin = i;
            while (i < n && isPyIdent(line[i])) {
                ++i;
            }
            const QString word = line.mid(begin, i - begin).toString();
            if (i < n && (line[i] == '"' || line[i] == '\'') && word.size() <= 2
                && QStringLiteral("rRbBfFuU").contains(word[0])
                && (word.size() == 1 || QStringLiteral("rRbBfF").contains(word[1]))) {
                // A string prefix: part of the string.
                const QChar q = line[i];
                const bool triple = i + 2 < n && line[i + 1] == q && line[i + 2] == q;
                bool open = false;
                i = scanString(i + (triple ? 3 : 1), q, triple, &open);
                tokens.append({begin, i - begin, TokenKind::String});
                if (open) {
                    state = q == '"' ? kPyTripleDouble : kPyTripleSingle;
                }
            } else if (word == QLatin1String("True") || word == QLatin1String("False")
                       || word == QLatin1String("None")) {
                tokens.append({begin, i - begin, TokenKind::Constant});
            } else if (pythonKeywords().contains(word)) {
                tokens.append({begin, i - begin, TokenKind::Keyword});
            }
        } else if (c.isDigit() || (c == '.' && i + 1 < n && line[i + 1].isDigit())) {
            const int begin = i;
            while (i < n && (line[i].isLetterOrNumber() || line[i] == '.' || line[i] == '_'
                             || ((line[i] == '+' || line[i] == '-') && i > begin
                                 && (line[i - 1] == 'e' || line[i - 1] == 'E')))) {
                ++i;
            }
            tokens.append({begin, i - begin, TokenKind::Number});
        } else {
            ++i;
        }
    }
    *stateOut = state;
    return tokens;
}

}  // namespace

bool isHighlightLanguage(const QString& language) {
    return language == QLatin1String("scheme") || language == QLatin1String("python");
}

QVector<CodeToken> tokenizeLine(const QString& language, QStringView line, int stateIn, int* stateOut) {
    int ignored = 0;
    int* out = stateOut ? stateOut : &ignored;
    *out = 0;
    if (language == QLatin1String("scheme")) {
        return tokenizeScheme(line, stateIn, out);
    }
    if (language == QLatin1String("python")) {
        return tokenizePython(line, stateIn, out);
    }
    return {};
}

}  // namespace zinc::ui
