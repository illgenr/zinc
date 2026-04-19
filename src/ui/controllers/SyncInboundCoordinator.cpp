#include "ui/controllers/SyncInboundCoordinator.hpp"

#include <QMetaObject>
#include <QVariant>

namespace zinc::ui {

SyncInboundCoordinator::SyncInboundCoordinator(QObject* parent)
    : QObject(parent) {
    flush_timer_.setSingleShot(true);
    flush_timer_.setInterval(0);
    connect(&flush_timer_, &QTimer::timeout,
            this, &SyncInboundCoordinator::flushPendingIncomingSnapshots);
}

QObject* SyncInboundCoordinator::dataStore() const {
    return data_store_;
}

void SyncInboundCoordinator::setDataStore(QObject* store) {
    data_store_ = store;
}

bool SyncInboundCoordinator::applyingIncomingSnapshots() const {
    return applying_incoming_snapshots_;
}

void SyncInboundCoordinator::enqueueSnapshot(const QVariantList& attachments,
                                             const QVariantList& pages,
                                             const QVariantList& deletedPages,
                                             const QVariantList& notebooks,
                                             const QVariantList& deletedNotebooks,
                                             const QVariantList& blocks) {
    if (!data_store_) {
        return;
    }

    if (!attachments.isEmpty()) {
        pending_attachments_.append(QVariant::fromValue(attachments));
    }
    if (!pages.isEmpty()) {
        pending_pages_.append(QVariant::fromValue(pages));
    }
    if (!deletedPages.isEmpty()) {
        pending_deleted_pages_.append(QVariant::fromValue(deletedPages));
    }
    if (!notebooks.isEmpty()) {
        pending_notebooks_.append(QVariant::fromValue(notebooks));
    }
    if (!deletedNotebooks.isEmpty()) {
        pending_deleted_notebooks_.append(QVariant::fromValue(deletedNotebooks));
    }
    if (!blocks.isEmpty()) {
        pending_blocks_.append(QVariant::fromValue(blocks));
    }

    queueFlush();
}

void SyncInboundCoordinator::flushPendingIncomingSnapshots() {
    flush_timer_.stop();
    flush_pending_queued_ = false;

    const auto pendingAttachments = pending_attachments_;
    const auto pendingPages = pending_pages_;
    const auto pendingDeletedPages = pending_deleted_pages_;
    const auto pendingNotebooks = pending_notebooks_;
    const auto pendingDeletedNotebooks = pending_deleted_notebooks_;
    const auto pendingBlocks = pending_blocks_;

    pending_attachments_.clear();
    pending_pages_.clear();
    pending_deleted_pages_.clear();
    pending_notebooks_.clear();
    pending_deleted_notebooks_.clear();
    pending_blocks_.clear();

    const auto totalBatches =
        pendingAttachments.size() +
        pendingPages.size() +
        pendingDeletedPages.size() +
        pendingNotebooks.size() +
        pendingDeletedNotebooks.size() +
        pendingBlocks.size();
    if (totalBatches == 0 || !data_store_) {
        return;
    }

    applying_incoming_snapshots_ = true;
    emit applyingIncomingSnapshotsChanged();

    for (const auto& batch : pendingAttachments) {
        invokeApply("applyAttachmentUpdates", batch.toList());
    }

    for (const auto& batch : pendingPages) {
        invokeApply("applyPageUpdates", batch.toList());
    }

    for (const auto& batch : pendingDeletedPages) {
        invokeApply("applyDeletedPageUpdates", batch.toList());
    }

    for (const auto& batch : pendingNotebooks) {
        invokeApply("applyNotebookUpdates", batch.toList(), true);
    }

    for (const auto& batch : pendingDeletedNotebooks) {
        invokeApply("applyDeletedNotebookUpdates", batch.toList(), true);
    }

    for (const auto& batch : pendingBlocks) {
        invokeApply("applyBlockUpdates", batch.toList());
    }

    applying_incoming_snapshots_ = false;
    emit applyingIncomingSnapshotsChanged();
    emit incomingSnapshotsApplied();
}

void SyncInboundCoordinator::resetPendingIncomingSnapshots() {
    flush_timer_.stop();
    flush_pending_queued_ = false;
    pending_pages_.clear();
    pending_deleted_pages_.clear();
    pending_notebooks_.clear();
    pending_deleted_notebooks_.clear();
    pending_attachments_.clear();
    pending_blocks_.clear();
}

void SyncInboundCoordinator::queueFlush() {
    if (flush_pending_queued_) {
        return;
    }
    flush_pending_queued_ = true;
    flush_timer_.start();
}

bool SyncInboundCoordinator::invokeApply(const char* methodName,
                                         const QVariantList& batch,
                                         bool optional) {
    if (!data_store_) {
        return false;
    }

    const auto invoked = QMetaObject::invokeMethod(
        data_store_,
        methodName,
        Qt::DirectConnection,
        Q_ARG(QVariantList, batch));
    if (!invoked && !optional) {
        qWarning() << "SYNC: missing inbound apply method" << methodName;
    }
    return invoked;
}

} // namespace zinc::ui
