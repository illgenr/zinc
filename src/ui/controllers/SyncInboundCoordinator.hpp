#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantList>

namespace zinc::ui {

class SyncInboundCoordinator : public QObject {
    Q_OBJECT

public:
    explicit SyncInboundCoordinator(QObject* parent = nullptr);

    [[nodiscard]] QObject* dataStore() const;
    void setDataStore(QObject* store);
    [[nodiscard]] bool applyingIncomingSnapshots() const;

    void enqueueSnapshot(const QVariantList& attachments,
                         const QVariantList& pages,
                         const QVariantList& deletedPages,
                         const QVariantList& notebooks,
                         const QVariantList& deletedNotebooks,
                         const QVariantList& blocks);

    Q_INVOKABLE void flushPendingIncomingSnapshots();
    Q_INVOKABLE void resetPendingIncomingSnapshots();

signals:
    void applyingIncomingSnapshotsChanged();
    void incomingSnapshotsApplied();

private:
    void queueFlush();
    bool invokeApply(const char* methodName, const QVariantList& batch, bool optional = false);

    quint64 session_generation_ = 0;
    QPointer<QObject> data_store_;
    QVariantList pending_pages_;
    QVariantList pending_deleted_pages_;
    QVariantList pending_notebooks_;
    QVariantList pending_deleted_notebooks_;
    QVariantList pending_attachments_;
    QVariantList pending_blocks_;
    bool flush_pending_queued_ = false;
    bool applying_incoming_snapshots_ = false;
    QTimer flush_timer_;
};

} // namespace zinc::ui
