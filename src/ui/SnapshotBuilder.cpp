#include "ui/SnapshotBuilder.hpp"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>

namespace zinc::ui {

namespace {

QVariantMap payload_with_empty_categories(const QVariantMap& basePayload) {
    QVariantMap payload = basePayload;
    payload.insert(QStringLiteral("pages"), QVariantList{});
    payload.insert(QStringLiteral("deletedPages"), QVariantList{});
    payload.insert(QStringLiteral("notebooks"), QVariantList{});
    payload.insert(QStringLiteral("deletedNotebooks"), QVariantList{});
    payload.insert(QStringLiteral("attachments"), QVariantList{});
    return payload;
}

int payload_size_bytes(const QVariantMap& payload) {
    return QJsonDocument::fromVariant(payload).toJson(QJsonDocument::Compact).size();
}

QString attachment_id_from_entry(const QVariantMap& entry, const QString& idField) {
    const QString preferredId = entry.value(idField).toString();
    if (!preferredId.isEmpty()) {
        return preferredId;
    }
    const QString attachmentId = entry.value(QStringLiteral("attachmentId")).toString();
    if (!attachmentId.isEmpty()) {
        return attachmentId;
    }
    return entry.value(QStringLiteral("id")).toString();
}

QVariantMap chunk_payload(const QVariantMap& basePayload,
                          const QString& category,
                          const QVariantList& items,
                          bool fullFlag) {
    QVariantMap payload = payload_with_empty_categories(basePayload);
    payload.insert(category, items);
    payload.insert(QStringLiteral("full"), fullFlag);
    return payload;
}

} // namespace

SnapshotBuilder::SnapshotBuilder(QObject* parent)
    : QObject(parent) {}

SnapshotBuilder* SnapshotBuilder::create(QQmlEngine* engine, QJSEngine*) {
    static SnapshotBuilder instance;
    if (engine) {
        QQmlEngine::setObjectOwnership(&instance, QQmlEngine::CppOwnership);
    }
    return &instance;
}

QVariantMap SnapshotBuilder::buildPayloadBase(const QString& workspaceId,
                                              const QVariantMap& options) const {
    QVariantMap payload;
    payload.insert(QStringLiteral("v"), 3);
    payload.insert(QStringLiteral("workspaceId"), workspaceId);
    payload.insert(QStringLiteral("full"), options.value(QStringLiteral("full")).toBool());
    payload.insert(QStringLiteral("pages"), options.value(QStringLiteral("pages"), QVariantList{}));
    payload.insert(QStringLiteral("deletedPages"), options.value(QStringLiteral("deletedPages"), QVariantList{}));
    payload.insert(QStringLiteral("notebooks"), options.value(QStringLiteral("notebooks"), QVariantList{}));
    payload.insert(QStringLiteral("deletedNotebooks"), options.value(QStringLiteral("deletedNotebooks"), QVariantList{}));
    payload.insert(QStringLiteral("attachments"), options.value(QStringLiteral("attachments"), QVariantList{}));

    if (options.contains(QStringLiteral("workspaceProposal"))) {
        payload.insert(QStringLiteral("workspaceProposal"), options.value(QStringLiteral("workspaceProposal")));
    }
    if (options.contains(QStringLiteral("workspaceDecisionLocked"))) {
        payload.insert(QStringLiteral("workspaceDecisionLocked"), options.value(QStringLiteral("workspaceDecisionLocked")));
    }
    if (options.contains(QStringLiteral("deviceName"))) {
        payload.insert(QStringLiteral("deviceName"), options.value(QStringLiteral("deviceName")));
    }

    return payload;
}

QVariantMap SnapshotBuilder::advanceCursorFrom(const QVariantList& items,
                                               const QString& cursorAt,
                                               const QString& cursorId,
                                               const QString& cursorAtField,
                                               const QString& idField) const {
    QString nextCursorAt = cursorAt;
    QString nextCursorId = cursorId;

    for (const auto& itemValue : items) {
        const QVariantMap entry = itemValue.toMap();
        const QString updatedAt = entry.value(cursorAtField).toString();
        const QString entryId = entry.value(idField).toString();
        if (nextCursorAt.isEmpty() ||
            updatedAt > nextCursorAt ||
            (updatedAt == nextCursorAt && entryId > nextCursorId)) {
            nextCursorAt = updatedAt;
            nextCursorId = entryId;
        }
    }

    return {
        {QStringLiteral("cursorAt"), nextCursorAt},
        {QStringLiteral("cursorId"), nextCursorId},
    };
}

QVariantList SnapshotBuilder::collectAttachmentIdsFromPages(const QVariantList& pages) const {
    static const QRegularExpression attachmentRegex(
        QStringLiteral(R"(image://attachments/([0-9a-fA-F-]{36}))"));

    QVariantList output;
    QSet<QString> seen;

    for (const auto& pageValue : pages) {
        const QVariantMap page = pageValue.toMap();
        const QString markdown = page.value(QStringLiteral("contentMarkdown")).toString();
        auto it = attachmentRegex.globalMatch(markdown);
        while (it.hasNext()) {
            const auto match = it.next();
            const QString attachmentId = match.captured(1);
            if (!attachmentId.isEmpty() && !seen.contains(attachmentId)) {
                seen.insert(attachmentId);
                output.append(attachmentId);
            }
        }
    }

    return output;
}

QVariantList SnapshotBuilder::filterAttachmentsNotYetSent(const QVariantList& attachments,
                                                          const QString& cursorAt,
                                                          const QString& cursorId,
                                                          const QString& cursorAtField,
                                                          const QString& idField) const {
    if (attachments.isEmpty() || cursorAt.isEmpty()) {
        return attachments;
    }

    QVariantList output;
    for (const auto& attachmentValue : attachments) {
        const QVariantMap entry = attachmentValue.toMap();
        const QString updatedAt = entry.value(cursorAtField).toString();
        const QString entryId = attachment_id_from_entry(entry, idField);
        if (updatedAt > cursorAt || (updatedAt == cursorAt && entryId > cursorId)) {
            output.append(entry);
        }
    }
    return output;
}

QVariantList SnapshotBuilder::mergeAttachments(const QVariantList& primaryList,
                                               const QVariantList& extraList) const {
    QVariantList output;
    QSet<QString> seen;

    const auto addEntries = [&](const QVariantList& entries) {
        for (const auto& entryValue : entries) {
            const QVariantMap entry = entryValue.toMap();
            const QString id = attachment_id_from_entry(entry, QStringLiteral("attachmentId"));
            if (id.isEmpty() || seen.contains(id)) {
                continue;
            }
            seen.insert(id);
            output.append(entry);
        }
    };

    addEntries(primaryList);
    addEntries(extraList);
    return output;
}

QVariantList SnapshotBuilder::buildChunkedPayloads(const QVariantMap& basePayload,
                                                   const QVariantMap& itemsByCategory,
                                                   bool full,
                                                   int maxPayloadBytes) const {
    const QStringList categories = {
        QStringLiteral("pages"),
        QStringLiteral("deletedPages"),
        QStringLiteral("notebooks"),
        QStringLiteral("deletedNotebooks"),
        QStringLiteral("attachments"),
    };

    QVariantList output;
    int chunkIndex = 0;

    for (const QString& category : categories) {
        const QVariantList categoryItems = itemsByCategory.value(category).toList();
        if (categoryItems.isEmpty()) {
            continue;
        }

        QVariantList current;
        for (const auto& itemValue : categoryItems) {
            QVariantList next = current;
            next.append(itemValue);
            const QVariantMap payload = chunk_payload(basePayload, category, next, full && chunkIndex == 0);
            const int size = payload_size_bytes(payload);
            if (!current.isEmpty() && size > maxPayloadBytes) {
                output.append(chunk_payload(basePayload, category, current, full && chunkIndex == 0));
                ++chunkIndex;
                current = {itemValue};
            } else {
                current = next;
            }
        }

        if (!current.isEmpty()) {
            output.append(chunk_payload(basePayload, category, current, full && chunkIndex == 0));
            ++chunkIndex;
        }
    }

    return output;
}

} // namespace zinc::ui
