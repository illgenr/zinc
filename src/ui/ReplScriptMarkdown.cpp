#include "ui/ReplScriptMarkdown.hpp"

#include <QStringList>

#include <algorithm>

namespace zinc::ui {
namespace {

int longestBacktickRun(const QString& text) {
    int best = 0;
    int run = 0;
    for (const QChar c : text) {
        run = c == QLatin1Char('`') ? run + 1 : 0;
        best = std::max(best, run);
    }
    return best;
}

// Length of the backtick run opening `line` (after at most 3 spaces), 0 when it is not one.
int fenceLength(const QString& line, int& indent) {
    indent = 0;
    while (indent < line.size() && indent < 4 && line.at(indent) == QLatin1Char(' ')) ++indent;
    if (indent > 3) return 0;
    int n = 0;
    while (indent + n < line.size() && line.at(indent + n) == QLatin1Char('`')) ++n;
    return n >= 3 ? n : 0;
}

}  // namespace

QString buildReplScriptMarkdown(const QString& fence, const QString& text) {
    const QString ticks(std::max(3, longestBacktickRun(text) + 1), QLatin1Char('`'));
    return ticks + fence + QLatin1Char('\n') + text + QLatin1Char('\n') + ticks + QLatin1Char('\n');
}

ReplScriptDocument parseReplScriptMarkdown(const QString& markdown) {
    const QString normalized = QString(markdown).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QStringList lines = normalized.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        int indent = 0;
        const int open = fenceLength(lines.at(i), indent);
        if (open == 0) continue;
        const QString info = lines.at(i).mid(indent + open).trimmed();
        if (info.contains(QLatin1Char('`'))) continue;  // inline code, not a fence
        int close = -1;
        for (int j = i + 1; j < lines.size(); ++j) {
            int closeIndent = 0;
            const int n = fenceLength(lines.at(j), closeIndent);
            if (n >= open && lines.at(j).mid(closeIndent + n).trimmed().isEmpty()) {
                close = j;
                break;
            }
        }
        // An unclosed fence runs to the end of the document, as in CommonMark.
        const int end = close < 0 ? lines.size() : close;
        QStringList body = lines.mid(i + 1, end - i - 1);
        if (close < 0 && !body.isEmpty() && body.last().isEmpty()) body.removeLast();
        return {true, info, body.join(QLatin1Char('\n'))};
    }
    return {false, QString(), normalized};
}

}  // namespace zinc::ui
