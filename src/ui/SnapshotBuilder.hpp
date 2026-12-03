#pragma once

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

namespace zinc::ui {

class SnapshotBuilder : public QObject {
    Q_OBJECT

public:
    explicit SnapshotBuilder(QObject* parent = nullptr);

    static SnapshotBuilder& instance();

    Q_INVOKABLE QVariantMap buildPayloadBase(const QString& workspaceId,
                                             const QVariantMap& options = {}) const;
    Q_INVOKABLE QVariantMap advanceCursorFrom(const QVariantList& items,
                                             const QString& cursorAt,
                                             const QString& cursorId,
                                             const QString& cursorAtField,
                                             const QString& idField) const;
    Q_INVOKABLE QVariantList collectAttachmentIdsFromPages(const QVariantList& pages) const;
    Q_INVOKABLE QVariantList filterAttachmentsNotYetSent(const QVariantList& attachments,
                                                         const QString& cursorAt,
                                                         const QString& cursorId,
                                                         const QString& cursorAtField,
                                                         const QString& idField) const;
    Q_INVOKABLE QVariantList mergeAttachments(const QVariantList& primaryList,
                                              const QVariantList& extraList) const;
    Q_INVOKABLE QVariantList buildChunkedPayloads(const QVariantMap& basePayload,
                                                  const QVariantMap& itemsByCategory,
                                                  bool full,
                                                  int maxPayloadBytes) const;
};

} // namespace zinc::ui
