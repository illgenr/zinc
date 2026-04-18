#include <catch2/catch_test_macros.hpp>

#include "ui/SnapshotBuilder.hpp"

namespace {

QVariantMap attachment(const QString& id, const QString& updatedAt) {
    return {
        {QStringLiteral("attachmentId"), id},
        {QStringLiteral("updatedAt"), updatedAt},
    };
}

QVariantMap page(const QString& pageId, const QString& updatedAt, const QString& markdown = QString()) {
    QVariantMap value{
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("updatedAt"), updatedAt},
    };
    if (!markdown.isEmpty()) {
        value.insert(QStringLiteral("contentMarkdown"), markdown);
    }
    return value;
}

} // namespace

TEST_CASE("SnapshotBuilder: buildPayloadBase keeps sync payload defaults", "[qml][sync]") {
    zinc::ui::SnapshotBuilder builder;

    const QVariantMap payload = builder.buildPayloadBase(
        QStringLiteral("workspace-1"),
        {
            {QStringLiteral("full"), true},
            {QStringLiteral("workspaceProposal"), QStringLiteral("Shared Workspace")},
            {QStringLiteral("workspaceDecisionLocked"), true},
            {QStringLiteral("deviceName"), QStringLiteral("Tablet")},
        });

    REQUIRE(payload.value(QStringLiteral("v")).toInt() == 3);
    REQUIRE(payload.value(QStringLiteral("workspaceId")).toString() == QStringLiteral("workspace-1"));
    REQUIRE(payload.value(QStringLiteral("full")).toBool());
    REQUIRE(payload.value(QStringLiteral("pages")).toList().isEmpty());
    REQUIRE(payload.value(QStringLiteral("deletedPages")).toList().isEmpty());
    REQUIRE(payload.value(QStringLiteral("notebooks")).toList().isEmpty());
    REQUIRE(payload.value(QStringLiteral("deletedNotebooks")).toList().isEmpty());
    REQUIRE(payload.value(QStringLiteral("attachments")).toList().isEmpty());
    REQUIRE(payload.value(QStringLiteral("workspaceProposal")).toString() == QStringLiteral("Shared Workspace"));
    REQUIRE(payload.value(QStringLiteral("workspaceDecisionLocked")).toBool());
    REQUIRE(payload.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Tablet"));
}

TEST_CASE("SnapshotBuilder: advanceCursorFrom matches existing cursor ordering", "[qml][sync]") {
    zinc::ui::SnapshotBuilder builder;

    const QVariantMap cursor = builder.advanceCursorFrom(
        {
            page(QStringLiteral("page-a"), QStringLiteral("2026-01-01 00:00:00.000")),
            page(QStringLiteral("page-c"), QStringLiteral("2026-01-02 00:00:00.000")),
            page(QStringLiteral("page-b"), QStringLiteral("2026-01-02 00:00:00.000")),
        },
        QStringLiteral("2025-12-31 00:00:00.000"),
        QStringLiteral("page-z"),
        QStringLiteral("updatedAt"),
        QStringLiteral("pageId"));

    REQUIRE(cursor.value(QStringLiteral("cursorAt")).toString() == QStringLiteral("2026-01-02 00:00:00.000"));
    REQUIRE(cursor.value(QStringLiteral("cursorId")).toString() == QStringLiteral("page-c"));
}

TEST_CASE("SnapshotBuilder: collectAttachmentIdsFromPages deduplicates referenced images", "[qml][sync]") {
    zinc::ui::SnapshotBuilder builder;

    const QVariantList ids = builder.collectAttachmentIdsFromPages({
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:00.000"),
             QStringLiteral("![a](image://attachments/11111111-1111-1111-1111-111111111111)\n"
                            "![b](image://attachments/22222222-2222-2222-2222-222222222222)")),
        page(QStringLiteral("page-2"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("repeat image://attachments/11111111-1111-1111-1111-111111111111")),
    });

    REQUIRE(ids == QVariantList{
        QStringLiteral("11111111-1111-1111-1111-111111111111"),
        QStringLiteral("22222222-2222-2222-2222-222222222222"),
    });
}

TEST_CASE("SnapshotBuilder: filterAttachmentsNotYetSent uses cursor boundary", "[qml][sync]") {
    zinc::ui::SnapshotBuilder builder;

    const QVariantList filtered = builder.filterAttachmentsNotYetSent(
        {
            attachment(QStringLiteral("a"), QStringLiteral("2026-01-01 00:00:00.000")),
            attachment(QStringLiteral("b"), QStringLiteral("2026-01-01 00:00:00.000")),
            attachment(QStringLiteral("c"), QStringLiteral("2026-01-01 00:00:01.000")),
        },
        QStringLiteral("2026-01-01 00:00:00.000"),
        QStringLiteral("a"),
        QStringLiteral("updatedAt"),
        QStringLiteral("attachmentId"));

    REQUIRE(filtered == QVariantList{
        attachment(QStringLiteral("b"), QStringLiteral("2026-01-01 00:00:00.000")),
        attachment(QStringLiteral("c"), QStringLiteral("2026-01-01 00:00:01.000")),
    });
}

TEST_CASE("SnapshotBuilder: mergeAttachments preserves primary entries and deduplicates extras", "[qml][sync]") {
    zinc::ui::SnapshotBuilder builder;

    const QVariantList merged = builder.mergeAttachments(
        {
            attachment(QStringLiteral("a"), QStringLiteral("2026-01-01 00:00:00.000")),
            attachment(QStringLiteral("b"), QStringLiteral("2026-01-01 00:00:01.000")),
        },
        {
            attachment(QStringLiteral("b"), QStringLiteral("2026-01-01 00:00:02.000")),
            attachment(QStringLiteral("c"), QStringLiteral("2026-01-01 00:00:03.000")),
        });

    REQUIRE(merged == QVariantList{
        attachment(QStringLiteral("a"), QStringLiteral("2026-01-01 00:00:00.000")),
        attachment(QStringLiteral("b"), QStringLiteral("2026-01-01 00:00:01.000")),
        attachment(QStringLiteral("c"), QStringLiteral("2026-01-01 00:00:03.000")),
    });
}

TEST_CASE("SnapshotBuilder: buildChunkedPayloads keeps category order and first-full semantics", "[qml][sync]") {
    zinc::ui::SnapshotBuilder builder;

    const QVariantMap basePayload = builder.buildPayloadBase(QStringLiteral("workspace-1"), {
        {QStringLiteral("full"), true},
    });

    const QVariantList payloads = builder.buildChunkedPayloads(
        basePayload,
        {
            {QStringLiteral("pages"), QVariantList{
                 page(QStringLiteral("page-1"), QStringLiteral("2026-01-01 00:00:00.000"), QStringLiteral("1234567890")),
                 page(QStringLiteral("page-2"), QStringLiteral("2026-01-01 00:00:01.000"), QStringLiteral("abcdefghij")),
             }},
            {QStringLiteral("deletedPages"), QVariantList{
                 QVariantMap{
                     {QStringLiteral("pageId"), QStringLiteral("page-deleted")},
                     {QStringLiteral("deletedAt"), QStringLiteral("2026-01-01 00:00:02.000")},
                 },
             }},
        },
        true,
        140);

    REQUIRE(payloads.size() == 3);

    const QVariantMap first = payloads.at(0).toMap();
    REQUIRE(first.value(QStringLiteral("full")).toBool());
    REQUIRE(first.value(QStringLiteral("pages")).toList().size() == 1);
    REQUIRE(first.value(QStringLiteral("deletedPages")).toList().isEmpty());

    const QVariantMap second = payloads.at(1).toMap();
    REQUIRE_FALSE(second.value(QStringLiteral("full")).toBool());
    REQUIRE(second.value(QStringLiteral("pages")).toList().size() == 1);

    const QVariantMap third = payloads.at(2).toMap();
    REQUIRE_FALSE(third.value(QStringLiteral("full")).toBool());
    REQUIRE(third.value(QStringLiteral("pages")).toList().isEmpty());
    REQUIRE(third.value(QStringLiteral("deletedPages")).toList().size() == 1);
}
