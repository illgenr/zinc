#include "extensions/EditorAssist.hpp"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QStringView>

#include <algorithm>

namespace zinc::extensions {

namespace {

bool splitsPair(QStringView text, int offset) {
    return offset > 0 && offset < text.size() && text.at(offset - 1).isHighSurrogate()
           && text.at(offset).isLowSurrogate();
}

// The code point starting at `i` and its length in UTF-16 units.
std::pair<char32_t, int> codePointAt(QStringView text, int i) {
    const QChar c = text.at(i);
    if (c.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
        return {QChar::surrogateToUcs4(c, text.at(i + 1)), 2};
    }
    return {c.unicode(), 1};
}

// The code point ending at `end` (exclusive) and its length.
std::pair<char32_t, int> codePointBefore(QStringView text, int end) {
    const QChar c = text.at(end - 1);
    if (c.isLowSurrogate() && end >= 2 && text.at(end - 2).isHighSurrogate()) {
        return {QChar::surrogateToUcs4(text.at(end - 2), c), 2};
    }
    return {c.unicode(), 1};
}

bool isIdentifierChar(char32_t cp, TokenSyntax syntax) {
    if (syntax == TokenSyntax::Word) {
        return cp == U'_' || QChar::isLetterOrNumber(cp);
    }
    if (QChar::isSpace(cp) || QChar::category(cp) == QChar::Other_Control) {
        return false;
    }
    switch (cp) {
    case U'(': case U')': case U'[': case U']': case U'{': case U'}':
    case U'"': case U';': case U'\'': case U'`': case U',': case U'|':
        return false;
    default:
        return true;
    }
}

bool hasControl(const QString& s) {
    return std::any_of(s.cbegin(), s.cend(), [](QChar c) {
        return c.unicode() < 0x20 || c.unicode() == 0x7f;
    });
}

// Cuts to `max` UTF-16 units without splitting a surrogate pair.
QString bounded(const QString& s, int max) {
    if (s.size() <= max) {
        return s;
    }
    int end = max;
    if (splitsPair(s, end)) {
        --end;
    }
    return s.left(end);
}

std::optional<int> jsonOffset(const QJsonValue& v) {
    if (!v.isDouble()) {
        return std::nullopt;
    }
    const double d = v.toDouble();
    if (d < 0 || d > 2e9 || d != static_cast<int>(d)) {
        return std::nullopt;
    }
    return static_cast<int>(d);
}

}  // namespace

bool isValidOffset(const QString& text, int offset) {
    return offset >= 0 && offset <= text.size() && !splitsPair(text, offset);
}

TokenSyntax tokenSyntaxFor(const QString& language) {
    return language == QLatin1String("scheme") ? TokenSyntax::Scheme : TokenSyntax::Word;
}

TokenRange identifierAt(const QString& text, int offset, TokenSyntax syntax) {
    offset = std::clamp(offset, 0, static_cast<int>(text.size()));
    if (splitsPair(text, offset)) {
        --offset;
    }
    int start = offset;
    while (start > 0) {
        const auto [cp, len] = codePointBefore(text, start);
        if (!isIdentifierChar(cp, syntax)) {
            break;
        }
        start -= len;
    }
    int end = offset;
    while (end < text.size()) {
        const auto [cp, len] = codePointAt(text, end);
        if (!isIdentifierChar(cp, syntax)) {
            break;
        }
        end += len;
    }
    return {start, end};
}

std::optional<CompletionItem> validateCompletion(const CompletionItem& item, const QString& text,
                                                 int cursor) {
    if (!isValidOffset(text, cursor) || !isValidOffset(text, item.replaceStart)
        || !isValidOffset(text, item.replaceEnd) || item.replaceStart > cursor
        || cursor > item.replaceEnd) {
        return std::nullopt;
    }
    if (item.label.isEmpty() || item.label.size() > limits::kMaxAssistLabelChars
        || hasControl(item.label) || item.insertText.isEmpty()
        || item.insertText.size() > limits::kMaxAssistInsertChars) {
        return std::nullopt;
    }
    CompletionItem out = item;
    out.detail = bounded(item.detail, limits::kMaxAssistDetailChars);
    out.documentation = bounded(item.documentation, limits::kMaxAssistDocChars);
    return out;
}

std::optional<HoverInfo> validateHover(const HoverInfo& info, const QString& text, int offset) {
    if (info.contents.isEmpty() || !isValidOffset(text, info.rangeStart)
        || !isValidOffset(text, info.rangeEnd) || info.rangeStart >= info.rangeEnd
        || offset < info.rangeStart || offset > info.rangeEnd) {
        return std::nullopt;
    }
    HoverInfo out = info;
    out.contents = bounded(info.contents, limits::kMaxAssistDocChars);
    return out;
}

QList<CompletionItem> validatedCompletions(const QList<CompletionItem>& items, const QString& text,
                                           int cursor) {
    QList<CompletionItem> out;
    QSet<QString> seen;
    for (const CompletionItem& item : items) {
        if (out.size() >= limits::kMaxCompletionItems) {
            break;
        }
        const auto valid = validateCompletion(item, text, cursor);
        if (valid && !seen.contains(valid->label)) {
            seen.insert(valid->label);
            out.append(*valid);
        }
    }
    return out;
}

std::optional<QList<CompletionItem>> parseWireCompletions(const QJsonValue& array,
                                                          const QString& text, int cursor,
                                                          TokenSyntax syntax) {
    if (!array.isArray()) {
        return std::nullopt;
    }
    const TokenRange token = identifierAt(text, cursor, syntax);
    QList<CompletionItem> items;
    // Parse a little past the cap: invalid items are dropped before it is applied.
    for (const QJsonValue& value : array.toArray()) {
        if (!value.isObject()) {
            return std::nullopt;
        }
        const QJsonObject object = value.toObject();
        static const QSet<QString> allowed{QStringLiteral("label"), QStringLiteral("detail"),
                                           QStringLiteral("documentation"),
                                           QStringLiteral("insertText"), QStringLiteral("start"),
                                           QStringLiteral("end")};
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (!allowed.contains(it.key())) {
                return std::nullopt;
            }
        }
        const auto stringField = [&](const char* key, QString* out, bool required) {
            const QJsonValue v = object.value(QLatin1String(key));
            if (v.isUndefined()) {
                return !required;
            }
            if (!v.isString()) {
                return false;
            }
            *out = v.toString();
            return true;
        };
        CompletionItem item;
        if (!stringField("label", &item.label, true) || !stringField("detail", &item.detail, false)
            || !stringField("documentation", &item.documentation, false)
            || !stringField("insertText", &item.insertText, false)) {
            return std::nullopt;
        }
        if (item.insertText.isEmpty()) {
            item.insertText = item.label;
        }
        item.replaceStart = token.start;
        item.replaceEnd = token.end;
        for (const auto& [key, target] :
             {std::pair{"start", &item.replaceStart}, std::pair{"end", &item.replaceEnd}}) {
            const QJsonValue v = object.value(QLatin1String(key));
            if (v.isUndefined()) {
                continue;
            }
            const auto offset = jsonOffset(v);
            if (!offset) {
                return std::nullopt;
            }
            *target = *offset;
        }
        items.append(item);
        if (items.size() > 4 * limits::kMaxCompletionItems) {
            break;
        }
    }
    return validatedCompletions(items, text, cursor);
}

QJsonArray completionsToJson(const QList<CompletionItem>& items) {
    QJsonArray out;
    for (const CompletionItem& item : items) {
        QJsonObject o{{QStringLiteral("label"), item.label},
                      {QStringLiteral("insertText"), item.insertText},
                      {QStringLiteral("start"), item.replaceStart},
                      {QStringLiteral("end"), item.replaceEnd}};
        if (!item.detail.isEmpty()) {
            o.insert(QStringLiteral("detail"), item.detail);
        }
        if (!item.documentation.isEmpty()) {
            o.insert(QStringLiteral("documentation"), item.documentation);
        }
        out.append(o);
    }
    return out;
}

std::optional<HoverInfo> parseWireHover(const QJsonValue& contents, const QJsonValue& start,
                                        const QJsonValue& end, const QString& text, int offset,
                                        TokenSyntax syntax) {
    if (!contents.isString()) {
        return std::nullopt;
    }
    const TokenRange token = identifierAt(text, offset, syntax);
    HoverInfo info{contents.toString(), token.start, token.end};
    if (!start.isUndefined()) {
        const auto s = jsonOffset(start);
        if (!s) {
            return std::nullopt;
        }
        info.rangeStart = *s;
    }
    if (!end.isUndefined()) {
        const auto e = jsonOffset(end);
        if (!e) {
            return std::nullopt;
        }
        info.rangeEnd = *e;
    }
    return validateHover(info, text, offset);
}

bool ticketMatches(const AssistTicket& ticket, const AssistTicket& current) {
    return ticket.ownerKey == current.ownerKey && ticket.blockId == current.blockId
           && ticket.documentRevision == current.documentRevision
           && ticket.sessionGeneration == current.sessionGeneration
           && (ticket.kind == AssistKind::Hover || ticket.cursor == current.cursor);
}

std::optional<AssistResult> assistResultFromWire(const AssistWireReply& reply, AssistKind kind,
                                                 const AssistRequest& request, const QString& sourceId,
                                                 int priority) {
    AssistResult result{sourceId, priority, {}, std::nullopt, true};
    const TokenSyntax syntax = tokenSyntaxFor(request.language);
    if (kind == AssistKind::Complete) {
        if (reply.items.isUndefined()) {
            return result;
        }
        const auto items = parseWireCompletions(reply.items, request.text, request.cursor, syntax);
        if (!items) {
            return std::nullopt;
        }
        result.items = *items;
        return result;
    }
    if (reply.contents.isUndefined() || reply.contents.isNull()) {
        return result;
    }
    const auto info = parseWireHover(reply.contents, reply.start, reply.end, request.text,
                                     request.cursor, syntax);
    if (!info) {
        // A reply that says something about no valid range is dropped, not an error to report.
        return reply.contents.isString() ? std::optional<AssistResult>(result) : std::nullopt;
    }
    result.hover = info;
    return result;
}

QList<CompletionItem> mergeCompletions(const QList<AssistResult>& results) {
    struct Entry {
        CompletionItem item;
        int priority = 0;
    };
    QList<Entry> entries;
    QHash<QString, int> byLabel;
    for (const AssistResult& result : results) {
        for (const CompletionItem& item : result.items) {
            const auto found = byLabel.constFind(item.label);
            if (found == byLabel.constEnd()) {
                byLabel.insert(item.label, entries.size());
                entries.append({item, result.priority});
                continue;
            }
            Entry& kept = entries[*found];
            if (result.priority > kept.priority) {
                CompletionItem better = item;
                if (better.detail.isEmpty()) better.detail = kept.item.detail;
                if (better.documentation.isEmpty()) better.documentation = kept.item.documentation;
                kept = {better, result.priority};
            } else {
                if (kept.item.detail.isEmpty()) kept.item.detail = item.detail;
                if (kept.item.documentation.isEmpty()) kept.item.documentation = item.documentation;
            }
        }
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        const int folded = a.item.label.compare(b.item.label, Qt::CaseInsensitive);
        return folded != 0 ? folded < 0 : a.item.label < b.item.label;
    });
    QList<CompletionItem> out;
    for (const Entry& e : std::as_const(entries)) {
        if (out.size() >= limits::kMaxCompletionItems) {
            break;
        }
        out.append(e.item);
    }
    return out;
}

std::optional<HoverInfo> pickHover(const QList<AssistResult>& results) {
    std::optional<HoverInfo> best;
    int bestPriority = -1;
    for (const AssistResult& r : results) {
        if (r.hover && r.priority > bestPriority) {
            best = r.hover;
            bestPriority = r.priority;
        }
    }
    return best;
}

}  // namespace zinc::extensions
