#include "application/DocumentTransform.hpp"

#include <QRegularExpression>
#include <QStringList>

#include "application/Limits.hpp"

namespace zinc::application {

namespace {

QJsonObject detailsFor(int index, const QString& field, const QString& reason) {
    return QJsonObject{{QStringLiteral("path"), QStringLiteral("params.blocks[%1].%2").arg(index).arg(field)},
                       {QStringLiteral("reason"), reason}};
}

bool hasUnpairedSurrogate(const QString& s) {
    for (qsizetype i = 0; i < s.size(); ++i) {
        const auto c = s.at(i);
        if (c.isHighSurrogate()) {
            if (i + 1 >= s.size() || !s.at(i + 1).isLowSurrogate()) return true;
            ++i;
        } else if (c.isLowSurrogate()) {
            return true;
        }
    }
    return false;
}

bool languageCharsOk(const QString& s) {
    for (const auto ch : s) {
        const auto u = ch.unicode();
        const bool ok = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '_' || u == '+' || u == '#' || u == '.' || u == '-';
        if (!ok) return false;
    }
    return true;
}

bool isAllBackticks(const QString& line) {
    const auto t = line.trimmed();
    if (t.size() < 3) return false;
    for (const auto c : t) {
        if (c != QLatin1Char('`')) return false;
    }
    return true;
}

// Backslash-escapes the character that would start another block on this line.
QString escapeParagraphLine(const QString& line) {
    static const QList<QRegularExpression> starts = {
        QRegularExpression(QStringLiteral(R"(^(\s*)(#)(?=#{0,5}(?:\s|$)))")),                 // heading
        QRegularExpression(QStringLiteral(R"(^(\s*)(>))")),                                     // quote
        QRegularExpression(QStringLiteral(R"(^(\s*)([-*+])(?=\s|$))")),                         // list item, rule
        QRegularExpression(QStringLiteral(R"(^(\s*)([-*_])(?=(?:\s*[-*_]){2,}\s*$))")),          // thematic break
        QRegularExpression(QStringLiteral(R"(^(\s*\d+)([.)])(?=\s|$))")),                       // numbered item
        QRegularExpression(QStringLiteral(R"(^(\s*)([`~])(?=[`~]{2}))")),                       // fence
        QRegularExpression(QStringLiteral(R"(^(\s*)(<)(?=!--|details|/details))")),             // comment, toggle
        QRegularExpression(QStringLiteral(R"(^(\s*)(\|))")),                                    // table row
        QRegularExpression(QStringLiteral(R"(^(\s*)(!)(?=\[))")),                               // image
    };
    for (const auto& re : starts) {
        const auto m = re.match(line);
        if (m.hasMatch()) {
            const auto pos = m.capturedEnd(1);
            return line.left(pos) + QLatin1Char('\\') + line.mid(pos);
        }
    }
    return line;
}

} // namespace

std::optional<ApiError> validateInsertBlocks(const QList<BlockSpec>& blocks) {
    if (blocks.isEmpty()) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("blocks must contain at least one block"), // i18n-ignore: API protocol text stays English
                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.blocks")}, {QStringLiteral("reason"), QStringLiteral("minItems")}});
    }
    if (blocks.size() > limits::kMaxBlocksPerInsert) {
        return makeError(ErrorCode::LimitExceeded, QStringLiteral("Too many blocks in one insert"), // i18n-ignore: API protocol text stays English
                         QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxBlocksPerInsert")},
                                     {QStringLiteral("max"), limits::kMaxBlocksPerInsert},
                                     {QStringLiteral("actual"), static_cast<qint64>(blocks.size())}});
    }
    for (int i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks.at(i);
        const bool code = b.type == QLatin1String("code");
        if (!code && b.type != QLatin1String("paragraph")) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Unsupported block type: ") + b.type, // i18n-ignore: API protocol text stays English
                             detailsFor(i, QStringLiteral("type"), QStringLiteral("unsupported-block-type")));
        }
        if (hasUnpairedSurrogate(b.text)) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Block text is not valid Unicode"), // i18n-ignore: API protocol text stays English
                             detailsFor(i, QStringLiteral("text"), QStringLiteral("invalid-text")));
        }
        if (!code) {
            if (!b.language.isEmpty()) {
                return makeError(ErrorCode::InvalidArguments, QStringLiteral("A paragraph has no language"), // i18n-ignore: API protocol text stays English
                                 detailsFor(i, QStringLiteral("language"), QStringLiteral("unknown-field")));
            }
            const auto lines = b.text.split(QLatin1Char('\n'));
            bool blank = b.text.isEmpty();
            for (const auto& line : lines) {
                if (line.trimmed().isEmpty()) blank = true;
            }
            if (blank) {
                return makeError(ErrorCode::InvalidArguments, // i18n-ignore: API protocol text stays English
                                 QStringLiteral("A paragraph must not be empty or contain a blank line; use one block per paragraph"),
                                 detailsFor(i, QStringLiteral("text"), QStringLiteral("paragraph-not-representable")));
            }
            continue;
        }
        if (b.language.toUtf8().size() > limits::kMaxCodeLanguageBytes) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Code language is too long"), // i18n-ignore: API protocol text stays English
                             detailsFor(i, QStringLiteral("language"), QStringLiteral("maxLength")));
        }
        if (!languageCharsOk(b.language)) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Code language has unsupported characters"), // i18n-ignore: API protocol text stays English
                             detailsFor(i, QStringLiteral("language"), QStringLiteral("pattern")));
        }
        if (b.language.startsWith(QStringLiteral("zinc-repl"), Qt::CaseInsensitive)) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Inserting runnable cells is not supported"), // i18n-ignore: API protocol text stays English
                             detailsFor(i, QStringLiteral("language"), QStringLiteral("reserved-language")));
        }
    }
    return std::nullopt;
}

QString codeFenceFor(const QString& text) {
    qsizetype longest = 0;
    for (const auto& line : text.split(QLatin1Char('\n'))) {
        if (isAllBackticks(line)) longest = std::max(longest, line.trimmed().size());
    }
    return QString(std::max<qsizetype>(3, longest + 1), QLatin1Char('`'));
}

QString blockContent(const BlockSpec& block) {
    if (block.type == QLatin1String("code")) return block.text;
    QStringList lines = block.text.split(QLatin1Char('\n'));
    for (auto& line : lines) line = escapeParagraphLine(line);
    return lines.join(QLatin1Char('\n'));
}

QString blockMarkdown(const BlockSpec& block) {
    if (block.type == QLatin1String("code")) {
        const auto fence = codeFenceFor(block.text);
        return fence + block.language + QLatin1Char('\n') + block.text + QLatin1Char('\n') + fence;
    }
    return blockContent(block);
}

QString blocksMarkdown(const QList<BlockSpec>& blocks) {
    QStringList parts;
    for (const auto& b : blocks) parts << blockMarkdown(b);
    return parts.join(QStringLiteral("\n\n"));
}

Splice spliceInsertAfter(const QString& markdown, qsizetype targetEnd, std::optional<qsizetype> nextStart, const QString& inserted) {
    Splice s;
    s.position = targetEnd;
    s.text = QStringLiteral("\n\n") + inserted;
    if (nextStart) {
        // Keep one blank line before the next block: count the newlines already between target and next.
        const auto gap = markdown.mid(targetEnd, *nextStart - targetEnd);
        qsizetype newlines = 0;
        for (const auto c : gap) newlines += c == QLatin1Char('\n') ? 1 : 0;
        if (newlines < 2) s.text += QStringLiteral("\n");
    }
    return s;
}

} // namespace zinc::application
