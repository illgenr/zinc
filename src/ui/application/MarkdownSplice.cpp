#include "ui/application/MarkdownSplice.hpp"

#include <QVariantMap>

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
        const auto& want = blocks.at(k);
        const bool code = want.type == QLatin1String("code");
        const bool same = got.value(QStringLiteral("blockType")).toString() == want.type
            && got.value(QStringLiteral("content")).toString() == blockContent(want)
            && (!code || got.value(QStringLiteral("language")).toString() == want.language);
        if (!same) return ApiResult<MarkdownInsertPlan>::err(unsupported(QStringLiteral("round-trip")));
    }
    return ApiResult<MarkdownInsertPlan>::ok(std::move(plan));
}

} // namespace zinc::ui
