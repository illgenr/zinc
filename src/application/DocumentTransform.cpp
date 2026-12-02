#include "application/DocumentTransform.hpp"

#include <QRegularExpression>
#include <QStringList>

#include "application/BlockHandle.hpp"
#include "application/Limits.hpp"

namespace zinc::application {

namespace {

QJsonObject detailsFor(const QString& prefix, const QString& field, const QString& reason) {
    return QJsonObject{{QStringLiteral("path"), prefix + QLatin1Char('.') + field},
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

std::optional<ApiError> validateBlock(const BlockSpec& b, const QString& pathPrefix) {
    const bool isParagraph = b.type == QLatin1String("paragraph");
    const bool isCode = b.type == QLatin1String("code");
    const bool isHeading = b.type == QLatin1String("heading");
    const bool isTodo = b.type == QLatin1String("todo");
    const bool isQuote = b.type == QLatin1String("quote");
    const bool isDivider = b.type == QLatin1String("divider");

    if (!isParagraph && !isCode && !isHeading && !isTodo && !isQuote && !isDivider) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("Unsupported block type: ") + b.type, // i18n-ignore: API protocol text stays English
                         detailsFor(pathPrefix, QStringLiteral("type"), QStringLiteral("unsupported-block-type")));
    }

    if (!isCode && !b.language.isEmpty()) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("Only code blocks may specify a language"), // i18n-ignore: API protocol text stays English
                         detailsFor(pathPrefix, QStringLiteral("language"), QStringLiteral("unknown-field")));
    }
    if (!isHeading && b.headingLevel != 0) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("Only heading blocks may specify headingLevel"), // i18n-ignore: API protocol text stays English
                         detailsFor(pathPrefix, QStringLiteral("headingLevel"), QStringLiteral("unknown-field")));
    }
    if (!isTodo && b.checked) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("Only todo blocks may specify checked"), // i18n-ignore: API protocol text stays English
                         detailsFor(pathPrefix, QStringLiteral("checked"), QStringLiteral("unknown-field")));
    }

    const auto textBytes = b.text.toUtf8().size();
    if (textBytes > limits::kMaxStringBytes) {
        return makeError(ErrorCode::LimitExceeded, QStringLiteral("Block text exceeds maximum string size"), // i18n-ignore: API protocol text stays English
                         QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxStringBytes")},
                                     {QStringLiteral("max"), limits::kMaxStringBytes},
                                     {QStringLiteral("actual"), static_cast<qint64>(textBytes)}});
    }
    if (hasUnpairedSurrogate(b.text)) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("Block text is not valid Unicode"), // i18n-ignore: API protocol text stays English
                         detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("invalid-text")));
    }

    if (isParagraph) {
        const auto lines = b.text.split(QLatin1Char('\n'));
        bool blank = b.text.isEmpty();
        for (const auto& line : lines) {
            if (line.trimmed().isEmpty()) blank = true;
        }
        if (blank) {
            return makeError(ErrorCode::InvalidArguments, // i18n-ignore: API protocol text stays English
                             QStringLiteral("A paragraph must not be empty or contain a blank line; use one block per paragraph"),
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("paragraph-not-representable")));
        }
        return std::nullopt;
    }

    if (isCode) {
        if (b.language.toUtf8().size() > limits::kMaxCodeLanguageBytes) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Code language is too long"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("language"), QStringLiteral("maxLength")));
        }
        if (!languageCharsOk(b.language)) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Code language has unsupported characters"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("language"), QStringLiteral("pattern")));
        }
        if (b.language.startsWith(QStringLiteral("zinc-repl"), Qt::CaseInsensitive)) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("Inserting runnable cells is not supported"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("language"), QStringLiteral("reserved-language")));
        }
        return std::nullopt;
    }

    if (isHeading) {
        if (b.headingLevel < 1 || b.headingLevel > 6) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("headingLevel must be between 1 and 6"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("headingLevel"), QStringLiteral("range")));
        }
        if (b.text.trimmed().isEmpty()) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("A heading must not be empty"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("empty-text")));
        }
        if (b.text.contains(QLatin1Char('\n')) || b.text.contains(QLatin1Char('\r'))) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("A heading must be a single line"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("single-line-required")));
        }
        return std::nullopt;
    }

    if (isTodo) {
        if (b.text.trimmed().isEmpty()) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("A todo item must not be empty"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("empty-text")));
        }
        if (b.text.contains(QLatin1Char('\n')) || b.text.contains(QLatin1Char('\r'))) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("A todo item must be a single line"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("single-line-required")));
        }
        return std::nullopt;
    }

    if (isQuote) {
        if (b.text.contains(QLatin1Char('\r'))) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("A quote must use LF line endings"), // i18n-ignore: API protocol text stays English
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("quote-not-representable")));
        }
        const auto lines = b.text.split(QLatin1Char('\n'));
        bool blank = b.text.isEmpty();
        for (const auto& line : lines) {
            if (line.trimmed().isEmpty()) blank = true;
        }
        if (blank) {
            return makeError(ErrorCode::InvalidArguments, // i18n-ignore: API protocol text stays English
                             QStringLiteral("A quote must not be empty or contain a blank line"),
                             detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("quote-not-representable")));
        }
        return std::nullopt;
    }

    // divider
    if (!b.text.isEmpty()) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("A divider block must not carry text"), // i18n-ignore: API protocol text stays English
                         detailsFor(pathPrefix, QStringLiteral("text"), QStringLiteral("unknown-field")));
    }
    return std::nullopt;
}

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
        if (const auto err = validateBlock(blocks.at(i), QStringLiteral("params.blocks[%1]").arg(i))) {
            return err;
        }
    }
    return std::nullopt;
}

std::optional<ApiError> validateBatchSteps(const QList<DocumentEditStep>& steps) {
    if (steps.isEmpty()) {
        return makeError(ErrorCode::InvalidArguments, QStringLiteral("operations must contain at least one step"), // i18n-ignore: API protocol text stays English
                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.operations")}, {QStringLiteral("reason"), QStringLiteral("minItems")}});
    }
    if (steps.size() > limits::kMaxBatchSteps) {
        return makeError(ErrorCode::LimitExceeded, QStringLiteral("Too many operations in one batch"), // i18n-ignore: API protocol text stays English
                         QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxOperationsPerBatch")},
                                     {QStringLiteral("max"), limits::kMaxBatchSteps},
                                     {QStringLiteral("actual"), static_cast<qint64>(steps.size())}});
    }
    int totalInserted = 0;
    for (int i = 0; i < steps.size(); ++i) {
        const auto& step = steps.at(i);
        const QString prefix = QStringLiteral("params.operations[%1]").arg(i);
        if (!decodeBlockHandle(step.handle)) {
            return makeError(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                             detailsFor(prefix, QStringLiteral("handle"), QStringLiteral("malformed-handle")));
        }
        switch (step.kind) {
        case DocumentEditStep::Kind::InsertAfter:
            if (step.blocks.isEmpty()) {
                return makeError(ErrorCode::InvalidArguments, QStringLiteral("blocks must contain at least one block"), // i18n-ignore: API protocol text stays English
                                 detailsFor(prefix, QStringLiteral("blocks"), QStringLiteral("minItems")));
            }
            totalInserted += static_cast<int>(step.blocks.size());
            if (totalInserted > limits::kMaxBlocksPerInsert) {
                return makeError(ErrorCode::LimitExceeded, QStringLiteral("Too many inserted blocks in one batch"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxBlocksPerInsert")},
                                             {QStringLiteral("max"), limits::kMaxBlocksPerInsert},
                                             {QStringLiteral("actual"), static_cast<qint64>(totalInserted)}});
            }
            for (int j = 0; j < step.blocks.size(); ++j) {
                if (const auto err = validateBlock(step.blocks.at(j), prefix + QStringLiteral(".blocks[%1]").arg(j))) {
                    return err;
                }
            }
            break;
        case DocumentEditStep::Kind::Update:
            if (const auto err = validateBlock(step.block, prefix + QStringLiteral(".block"))) {
                return err;
            }
            break;
        case DocumentEditStep::Kind::Delete:
            break;
        case DocumentEditStep::Kind::Move:
            if (step.position != QLatin1String("before") && step.position != QLatin1String("after")) {
                return makeError(ErrorCode::InvalidArguments, QStringLiteral("position must be 'before' or 'after'"), // i18n-ignore: API protocol text stays English
                                 detailsFor(prefix, QStringLiteral("position"), QStringLiteral("enum")));
            }
            if (step.handle == step.targetHandle) {
                return makeError(ErrorCode::InvalidArguments, QStringLiteral("handle and targetHandle must refer to different blocks"), // i18n-ignore: API protocol text stays English
                                 detailsFor(prefix, QStringLiteral("targetHandle"), QStringLiteral("same-block")));
            }
            if (!decodeBlockHandle(step.targetHandle)) {
                return makeError(ErrorCode::InvalidArguments, QStringLiteral("The target block handle is not valid"), // i18n-ignore: API protocol text stays English
                                 detailsFor(prefix, QStringLiteral("targetHandle"), QStringLiteral("malformed-handle")));
            }
            break;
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
    if (block.type == QLatin1String("divider")) return {};
    if (block.type == QLatin1String("paragraph")) {
        QStringList lines = block.text.split(QLatin1Char('\n'));
        for (auto& line : lines) line = escapeParagraphLine(line);
        return lines.join(QLatin1Char('\n'));
    }
    return block.text;
}

QString blockMarkdown(const BlockSpec& block) {
    if (block.type == QLatin1String("code")) {
        const auto fence = codeFenceFor(block.text);
        return fence + block.language + QLatin1Char('\n') + block.text + QLatin1Char('\n') + fence;
    }
    if (block.type == QLatin1String("heading")) {
        const int level = std::clamp(block.headingLevel == 0 ? 1 : block.headingLevel, 1, 6);
        return QString(level, QLatin1Char('#')) + QLatin1Char(' ') + block.text;
    }
    if (block.type == QLatin1String("todo")) {
        return (block.checked ? QStringLiteral("- [x] ") : QStringLiteral("- [ ] ")) + block.text;
    }
    if (block.type == QLatin1String("quote")) {
        const auto lines = block.text.split(QLatin1Char('\n'));
        QStringList quoted;
        quoted.reserve(lines.size());
        for (const auto& line : lines) quoted << (QStringLiteral("> ") + line);
        return quoted.join(QLatin1Char('\n'));
    }
    if (block.type == QLatin1String("divider")) {
        return QStringLiteral("---");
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
