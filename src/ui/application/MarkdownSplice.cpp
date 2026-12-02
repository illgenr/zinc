#include "ui/application/MarkdownSplice.hpp"

#include <QVariantMap>

#include "application/BlockHandle.hpp"
#include "application/DocumentTransform.hpp"
#include "ui/MarkdownBlocks.hpp"

namespace zinc::ui {

using namespace application;

namespace {

QVariantMap semantic(QVariantMap block) {
    block.remove(QStringLiteral("start"));
    block.remove(QStringLiteral("end"));
    block.remove(QStringLiteral("raw"));
    block.remove(QStringLiteral("blockId"));
    return block;
}

ApiError unsupported(const QString& why) {
    return makeError(ErrorCode::UnsupportedOperation,
                     QStringLiteral("The block cannot be placed exactly in this page's Markdown"), // i18n-ignore: API protocol text stays English
                     QJsonObject{{QStringLiteral("reason"), why}});
}

bool matchesBlockSpec(const QVariantMap& got, const BlockSpec& want) {
    if (got.value(QStringLiteral("blockType")).toString() != want.type) return false;
    if (got.value(QStringLiteral("content")).toString() != blockContent(want)) return false;
    if (want.type == QLatin1String("code") && got.value(QStringLiteral("language")).toString() != want.language) return false;
    if (want.type == QLatin1String("heading") && got.value(QStringLiteral("headingLevel")).toInt() != want.headingLevel) return false;
    if (want.type == QLatin1String("todo") && got.value(QStringLiteral("checked")).toBool() != want.checked) return false;
    return true;
}

} // namespace

int markdownBlockCount(const QString& markdown) {
    return static_cast<int>(MarkdownBlocks().parseWithSpans(markdown).size());
}

ApiResult<MarkdownInsertPlan> planMarkdownInsert(const QString& markdown, int afterOrdinal, const QList<BlockSpec>& blocks) {
    const MarkdownBlocks codec;
    const auto before = codec.parseWithSpans(markdown);
    if (afterOrdinal < 0 || afterOrdinal >= before.size()) {
        return fail<MarkdownInsertPlan>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                                        QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
    }
    const auto target = before.at(afterOrdinal).toMap();
    qsizetype contentEnd = target.value(QStringLiteral("end")).toInt();
    if (contentEnd > 0 && contentEnd <= markdown.size() && markdown.at(contentEnd - 1) == QLatin1Char('\n')) --contentEnd;
    std::optional<qsizetype> nextStart;
    if (afterOrdinal + 1 < before.size()) nextStart = before.at(afterOrdinal + 1).toMap().value(QStringLiteral("start")).toInt();

    const auto splice = spliceInsertAfter(markdown, contentEnd, nextStart, blocksMarkdown(blocks));
    MarkdownInsertPlan plan;
    plan.position = splice.position;
    plan.text = splice.text;
    plan.newMarkdown = markdown.left(splice.position) + splice.text + markdown.mid(splice.position);
    plan.firstNewOrdinal = afterOrdinal + 1;

    // Prove the placement: re-parse and compare block by block.
    const auto after = codec.parseWithSpans(plan.newMarkdown);
    const int n = static_cast<int>(blocks.size());
    if (after.size() != before.size() + n) return ApiResult<MarkdownInsertPlan>::err(unsupported(QStringLiteral("block-count")));
    for (int i = 0; i < before.size(); ++i) {
        const int j = i <= afterOrdinal ? i : i + n;
        if (semantic(before.at(i).toMap()) != semantic(after.at(j).toMap())) {
            return ApiResult<MarkdownInsertPlan>::err(unsupported(QStringLiteral("neighbour-changed")));
        }
    }
    for (int k = 0; k < n; ++k) {
        const auto got = after.at(afterOrdinal + 1 + k).toMap();
        if (!matchesBlockSpec(got, blocks.at(k))) return ApiResult<MarkdownInsertPlan>::err(unsupported(QStringLiteral("round-trip")));
    }
    return ApiResult<MarkdownInsertPlan>::ok(std::move(plan));
}

BlockItem blockItemFromMap(const QVariantMap& map, const QString& handle) {
    BlockItem item;
    item.handle = handle;
    item.type = map.value(QStringLiteral("blockType")).toString();
    item.text = map.value(QStringLiteral("content")).toString();
    const auto language = map.value(QStringLiteral("language")).toString();
    if (item.type == QLatin1String("code") || !language.isEmpty()) item.language = language;
    const int headingLevel = map.value(QStringLiteral("headingLevel")).toInt();
    if (headingLevel > 0) item.headingLevel = headingLevel;
    const bool checked = map.value(QStringLiteral("checked")).toBool();
    if (item.type == QLatin1String("todo") || checked) item.checked = checked;
    const bool collapsed = map.value(QStringLiteral("collapsed")).toBool();
    if (item.type == QLatin1String("toggle") || collapsed) item.collapsed = collapsed;
    const int depth = map.value(QStringLiteral("depth")).toInt();
    if (depth > 0) item.depth = depth;
    return item;
}

ApiResult<MarkdownEditPlan> planMarkdownUpdate(const QString& markdown, int ordinal, const BlockSpec& block) {
    const MarkdownBlocks codec;
    const auto before = codec.parseWithSpans(markdown);
    if (ordinal < 0 || ordinal >= before.size()) {
        return fail<MarkdownEditPlan>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                                      QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
    }
    const auto target = before.at(ordinal).toMap();
    const qsizetype start = target.value(QStringLiteral("start")).toInt();
    qsizetype end = target.value(QStringLiteral("end")).toInt();
    if (end > start && end <= markdown.size() && markdown.at(end - 1) == QLatin1Char('\n')) --end;

    const QString replacement = blockMarkdown(block);
    MarkdownEditPlan plan;
    plan.removeStart = start;
    plan.removeEnd = end;
    plan.insertText = replacement;
    plan.newMarkdown = markdown.left(start) + replacement + markdown.mid(end);
    plan.resultOrdinal = ordinal;

    const auto after = codec.parseWithSpans(plan.newMarkdown);
    if (after.size() != before.size()) return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("block-count")));
    for (int i = 0; i < before.size(); ++i) {
        if (i == ordinal) continue;
        if (semantic(before.at(i).toMap()) != semantic(after.at(i).toMap())) {
            return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("neighbour-changed")));
        }
    }
    const auto got = after.at(ordinal).toMap();
    if (!matchesBlockSpec(got, block)) return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("round-trip")));
    return ApiResult<MarkdownEditPlan>::ok(std::move(plan));
}

ApiResult<MarkdownEditPlan> planMarkdownDelete(const QString& markdown, int ordinal) {
    const MarkdownBlocks codec;
    const auto before = codec.parseWithSpans(markdown);
    if (ordinal < 0 || ordinal >= before.size()) {
        return fail<MarkdownEditPlan>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                                      QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
    }
    qsizetype removeStart = 0;
    qsizetype removeEnd = 0;
    if (before.size() == 1) {
        removeStart = 0;
        removeEnd = markdown.size();
    } else if (ordinal + 1 < before.size()) {
        removeStart = before.at(ordinal).toMap().value(QStringLiteral("start")).toInt();
        removeEnd = before.at(ordinal + 1).toMap().value(QStringLiteral("start")).toInt();
    } else {
        qsizetype prevEnd = before.at(ordinal - 1).toMap().value(QStringLiteral("end")).toInt();
        if (prevEnd > 0 && prevEnd <= markdown.size() && markdown.at(prevEnd - 1) == QLatin1Char('\n')) --prevEnd;
        qsizetype targetEnd = before.at(ordinal).toMap().value(QStringLiteral("end")).toInt();
        if (targetEnd > 0 && targetEnd <= markdown.size() && markdown.at(targetEnd - 1) == QLatin1Char('\n')) --targetEnd;
        removeStart = prevEnd;
        removeEnd = targetEnd;
    }

    MarkdownEditPlan plan;
    plan.removeStart = removeStart;
    plan.removeEnd = removeEnd;
    plan.newMarkdown = markdown.left(removeStart) + markdown.mid(removeEnd);
    plan.resultOrdinal = -1;

    const auto after = codec.parseWithSpans(plan.newMarkdown);
    if (after.size() != before.size() - 1) return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("block-count")));
    for (int i = 0; i < before.size(); ++i) {
        if (i == ordinal) continue;
        const int j = i < ordinal ? i : i - 1;
        if (semantic(before.at(i).toMap()) != semantic(after.at(j).toMap())) {
            return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("neighbour-changed")));
        }
    }
    return ApiResult<MarkdownEditPlan>::ok(std::move(plan));
}

ApiResult<MarkdownEditPlan> planMarkdownMove(const QString& markdown, int fromOrdinal, int targetOrdinal, bool beforePos) {
    const MarkdownBlocks codec;
    const auto before = codec.parseWithSpans(markdown);
    if (fromOrdinal < 0 || fromOrdinal >= before.size() || targetOrdinal < 0 || targetOrdinal >= before.size()) {
        return fail<MarkdownEditPlan>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                                      QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
    }
    if (fromOrdinal == targetOrdinal) {
        return fail<MarkdownEditPlan>(ErrorCode::InvalidArguments, QStringLiteral("handle and targetHandle must refer to different blocks"), // i18n-ignore: API protocol text stays English
                                      QJsonObject{{QStringLiteral("reason"), QStringLiteral("same-block")}});
    }
    const int destOrdinal = beforePos
        ? (fromOrdinal < targetOrdinal ? targetOrdinal - 1 : targetOrdinal)
        : (fromOrdinal < targetOrdinal ? targetOrdinal : targetOrdinal + 1);
    if (destOrdinal == fromOrdinal) {
        MarkdownEditPlan noop;
        noop.newMarkdown = markdown;
        noop.resultOrdinal = fromOrdinal;
        return ApiResult<MarkdownEditPlan>::ok(std::move(noop));
    }

    const auto fromMap = before.at(fromOrdinal).toMap();
    const qsizetype fromStart = fromMap.value(QStringLiteral("start")).toInt();
    qsizetype fromEnd = fromMap.value(QStringLiteral("end")).toInt();
    if (fromEnd > fromStart && fromEnd <= markdown.size() && markdown.at(fromEnd - 1) == QLatin1Char('\n')) --fromEnd;
    const QString movedRaw = markdown.mid(fromStart, fromEnd - fromStart);

    const auto delPlan = planMarkdownDelete(markdown, fromOrdinal);
    if (delPlan.is_err()) return delPlan;
    const QString intermediate = delPlan.unwrap().newMarkdown;
    const auto inter = codec.parseWithSpans(intermediate);
    if (inter.size() != before.size() - 1) return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("block-count")));

    QString newMarkdown;
    if (destOrdinal == 0) {
        const qsizetype firstStart = inter.at(0).toMap().value(QStringLiteral("start")).toInt();
        newMarkdown = intermediate.left(firstStart) + movedRaw + QStringLiteral("\n\n") + intermediate.mid(firstStart);
    } else {
        const auto prevMap = inter.at(destOrdinal - 1).toMap();
        qsizetype prevEnd = prevMap.value(QStringLiteral("end")).toInt();
        if (prevEnd > 0 && prevEnd <= intermediate.size() && intermediate.at(prevEnd - 1) == QLatin1Char('\n')) --prevEnd;
        std::optional<qsizetype> nextStart;
        if (destOrdinal < inter.size()) nextStart = inter.at(destOrdinal).toMap().value(QStringLiteral("start")).toInt();
        const auto splice = spliceInsertAfter(intermediate, prevEnd, nextStart, movedRaw);
        newMarkdown = intermediate.left(splice.position) + splice.text + intermediate.mid(splice.position);
    }

    const auto after = codec.parseWithSpans(newMarkdown);
    if (after.size() != before.size()) return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("block-count")));
    QList<int> expectedOrder;
    expectedOrder.reserve(before.size());
    for (int i = 0; i < before.size(); ++i) expectedOrder.append(i);
    expectedOrder.removeAt(fromOrdinal);
    expectedOrder.insert(destOrdinal, fromOrdinal);
    for (int i = 0; i < before.size(); ++i) {
        if (semantic(after.at(i).toMap()) != semantic(before.at(expectedOrder.at(i)).toMap())) {
            return ApiResult<MarkdownEditPlan>::err(unsupported(QStringLiteral("neighbour-changed")));
        }
    }

    qsizetype prefix = 0;
    const qsizetype minLen = std::min(markdown.size(), newMarkdown.size());
    while (prefix < minLen && markdown.at(prefix) == newMarkdown.at(prefix)) ++prefix;
    qsizetype suffix = 0;
    while (suffix < minLen - prefix
           && markdown.at(markdown.size() - 1 - suffix) == newMarkdown.at(newMarkdown.size() - 1 - suffix)) {
        ++suffix;
    }

    MarkdownEditPlan plan;
    plan.removeStart = prefix;
    plan.removeEnd = markdown.size() - suffix;
    plan.insertText = newMarkdown.mid(prefix, newMarkdown.size() - prefix - suffix);
    plan.newMarkdown = std::move(newMarkdown);
    plan.resultOrdinal = destOrdinal;
    return ApiResult<MarkdownEditPlan>::ok(std::move(plan));
}

ApiResult<MarkdownBatchPlan> planMarkdownBatch(const QString& markdown, const QList<DocumentEditStep>& steps) {
    const MarkdownBlocks codec;
    const auto initial = codec.parseWithSpans(markdown);
    QList<int> ids;
    ids.reserve(initial.size());
    for (int i = 0; i < initial.size(); ++i) ids.append(i);
    int nextId = static_cast<int>(initial.size());

    QString current = markdown;
    QList<QPair<int, QString>> insertedIds;

    const auto staleDeleted = []() {
        return fail<MarkdownBatchPlan>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                                       QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
    };

    for (const auto& step : steps) {
        const auto h = decodeBlockHandle(step.handle);
        if (!h) {
            return fail<MarkdownBatchPlan>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                                           QJsonObject{{QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
        }
        const int curOrd = ids.indexOf(h->ordinal);
        if (curOrd < 0) return staleDeleted();

        switch (step.kind) {
        case DocumentEditStep::Kind::InsertAfter: {
            const auto planned = planMarkdownInsert(current, curOrd, step.blocks);
            if (planned.is_err()) return ApiResult<MarkdownBatchPlan>::err(planned.unwrap_err());
            current = planned.unwrap().newMarkdown;
            for (int k = 0; k < step.blocks.size(); ++k) {
                const int newId = nextId++;
                ids.insert(curOrd + 1 + k, newId);
                insertedIds.append({newId, step.blocks.at(k).type});
            }
            break;
        }
        case DocumentEditStep::Kind::Update: {
            const auto planned = planMarkdownUpdate(current, curOrd, step.block);
            if (planned.is_err()) return ApiResult<MarkdownBatchPlan>::err(planned.unwrap_err());
            current = planned.unwrap().newMarkdown;
            break;
        }
        case DocumentEditStep::Kind::Delete: {
            const auto planned = planMarkdownDelete(current, curOrd);
            if (planned.is_err()) return ApiResult<MarkdownBatchPlan>::err(planned.unwrap_err());
            current = planned.unwrap().newMarkdown;
            ids.removeAt(curOrd);
            break;
        }
        case DocumentEditStep::Kind::Move: {
            const auto th = decodeBlockHandle(step.targetHandle);
            if (!th) {
                return fail<MarkdownBatchPlan>(ErrorCode::InvalidArguments, QStringLiteral("The target block handle is not valid"), // i18n-ignore: API protocol text stays English
                                               QJsonObject{{QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
            }
            const int targetOrd = ids.indexOf(th->ordinal);
            if (targetOrd < 0) return staleDeleted();
            const auto planned = planMarkdownMove(current, curOrd, targetOrd, step.position == QLatin1String("before"));
            if (planned.is_err()) return ApiResult<MarkdownBatchPlan>::err(planned.unwrap_err());
            current = planned.unwrap().newMarkdown;
            const int movedId = ids.takeAt(curOrd);
            ids.insert(planned.unwrap().resultOrdinal, movedId);
            break;
        }
        }
    }

    qsizetype prefix = 0;
    const qsizetype minLen = std::min(markdown.size(), current.size());
    while (prefix < minLen && markdown.at(prefix) == current.at(prefix)) ++prefix;
    qsizetype suffix = 0;
    while (suffix < minLen - prefix
           && markdown.at(markdown.size() - 1 - suffix) == current.at(current.size() - 1 - suffix)) {
        ++suffix;
    }

    MarkdownBatchPlan plan;
    plan.removeStart = prefix;
    plan.removeEnd = markdown.size() - suffix;
    plan.insertText = current.mid(prefix, current.size() - prefix - suffix);
    plan.newMarkdown = std::move(current);
    plan.insertedOrdinals.reserve(insertedIds.size());
    for (const auto& [newId, type] : insertedIds) {
        plan.insertedOrdinals.append({ids.indexOf(newId), type});
    }
    return ApiResult<MarkdownBatchPlan>::ok(std::move(plan));
}

} // namespace zinc::ui
