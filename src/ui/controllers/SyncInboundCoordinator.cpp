#include "ui/controllers/SyncInboundCoordinator.hpp"
#include "network/sync_trace.hpp"

#include <QDebug>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QVariant>

namespace {

bool inboundSyncDebugEnabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC")
        || qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC_UI")
        || qEnvironmentVariableIsSet("ZINC_PROFILE_SYNC");
}

qsizetype queuedItemCount(const QVariantList& batches) {
    qsizetype total = 0;
    for (const auto& batch : batches) {
        total += batch.toList().size();
    }
    return total;
}

QVariantList flattenBatches(const QVariantList& batches) {
    QVariantList flattened;
    for (const auto& batch : batches) {
        const auto items = batch.toList();
        flattened.reserve(flattened.size() + items.size());
        for (const auto& item : items) {
            flattened.append(item);
        }
    }
    return flattened;
}

QString pageIdentity(const QVariant& value) {
    const auto page = value.toMap();
    const auto pageId = page.value(QStringLiteral("pageId")).toString();
    return pageId.isEmpty() ? page.value(QStringLiteral("id")).toString() : pageId;
}

bool isContentPatchPage(const QVariant& value) {
    return value.toMap().contains(QStringLiteral("contentPatch"));
}

bool replacePendingPage(QVariantList& pendingPages, const QVariant& page) {
    const auto incomingId = pageIdentity(page);
    if (incomingId.isEmpty()) {
        return false;
    }

    for (qsizetype batchIndex = 0; batchIndex < pendingPages.size(); ++batchIndex) {
        auto batch = pendingPages.at(batchIndex).toList();
        for (qsizetype pageIndex = 0; pageIndex < batch.size(); ++pageIndex) {
            if (pageIdentity(batch.at(pageIndex)) == incomingId) {
                if (isContentPatchPage(batch.at(pageIndex))) {
                    return false;
                }
                batch[pageIndex] = page;
                pendingPages[batchIndex] = QVariant::fromValue(batch);
                return true;
            }
        }
    }
    return false;
}

int enqueuePendingPages(QVariantList& pendingPages, const QVariantList& pages) {
    QVariantList pagesToAppend;
    int replaced = 0;
    for (const auto& page : pages) {
        if (!isContentPatchPage(page) && replacePendingPage(pendingPages, page)) {
            replaced += 1;
        } else {
            pagesToAppend.append(page);
        }
    }
    if (!pagesToAppend.isEmpty()) {
        pendingPages.append(QVariant::fromValue(pagesToAppend));
    }
    return replaced;
}

} // namespace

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
    if (data_store_ == store) return;
    resetPendingIncomingSnapshots();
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

    const bool hasUpdates =
        !attachments.isEmpty() ||
        !pages.isEmpty() ||
        !deletedPages.isEmpty() ||
        !notebooks.isEmpty() ||
        !deletedNotebooks.isEmpty() ||
        !blocks.isEmpty();
    if (!hasUpdates) {
        return;
    }

    if (!attachments.isEmpty()) {
        pending_attachments_.append(QVariant::fromValue(attachments));
    }
    const int coalescedPages = pages.isEmpty() ? 0 : enqueuePendingPages(pending_pages_, pages);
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

    if (inboundSyncDebugEnabled()) {
        qInfo() << "[SYNC_PROFILE] SyncInboundCoordinator::enqueueSnapshot"
                << "attachments=" << attachments.size()
                << "pages=" << pages.size()
                << "deletedPages=" << deletedPages.size()
                << "notebooks=" << notebooks.size()
                << "deletedNotebooks=" << deletedNotebooks.size()
                << "blocks=" << blocks.size()
                << "coalescedPages=" << coalescedPages
                << "queuedPagesBatches=" << pending_pages_.size()
                << "queuedPageItems=" << queuedItemCount(pending_pages_)
                << "flushQueued=" << flush_pending_queued_;
    }

    if (!applying_incoming_snapshots_) {
        applying_incoming_snapshots_ = true;
        emit applyingIncomingSnapshotsChanged();
    }
    queueFlush();
}

void SyncInboundCoordinator::flushPendingIncomingSnapshots() {
    const auto generation = session_generation_;
    QElapsedTimer flushTimer;
    const auto debugEnabled = inboundSyncDebugEnabled();
    if (debugEnabled) {
        flushTimer.start();
    }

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
        if (debugEnabled) {
            qInfo() << "[SYNC_PROFILE] SyncInboundCoordinator::flushPendingIncomingSnapshots empty"
                    << "totalBatches=" << totalBatches
                    << "hasDataStore=" << (data_store_ != nullptr);
        }
        if (applying_incoming_snapshots_) {
            applying_incoming_snapshots_ = false;
            emit applyingIncomingSnapshotsChanged();
        }
        return;
    }

    if (debugEnabled) {
        qInfo() << "[SYNC_PROFILE] SyncInboundCoordinator::flushPendingIncomingSnapshots begin"
                << "attachmentBatches=" << pendingAttachments.size()
                << "attachmentItems=" << queuedItemCount(pendingAttachments)
                << "pageBatches=" << pendingPages.size()
                << "pageItems=" << queuedItemCount(pendingPages)
                << "deletedPageBatches=" << pendingDeletedPages.size()
                << "deletedPageItems=" << queuedItemCount(pendingDeletedPages)
                << "notebookBatches=" << pendingNotebooks.size()
                << "notebookItems=" << queuedItemCount(pendingNotebooks)
                << "deletedNotebookBatches=" << pendingDeletedNotebooks.size()
                << "deletedNotebookItems=" << queuedItemCount(pendingDeletedNotebooks)
                << "blockBatches=" << pendingBlocks.size()
                << "blockItems=" << queuedItemCount(pendingBlocks);
    }
    network::write_sync_trace(QStringLiteral("inbound_flush_start"), {
        {QStringLiteral("pageBatches"), pendingPages.size()},
        {QStringLiteral("pageItems"), static_cast<int>(queuedItemCount(pendingPages))},
        {QStringLiteral("attachmentBatches"), pendingAttachments.size()},
        {QStringLiteral("attachmentItems"), static_cast<int>(queuedItemCount(pendingAttachments))},
    });

    for (const auto& batch : pendingAttachments) {
        invokeApply("applyAttachmentUpdates", batch.toList());
        if (session_generation_ != generation) return;
    }

    const auto pageUpdates = flattenBatches(pendingPages);
    if (!pageUpdates.isEmpty()) {
        invokeApply("applyPageUpdates", pageUpdates);
        if (session_generation_ != generation) return;
    }

    for (const auto& batch : pendingDeletedPages) {
        invokeApply("applyDeletedPageUpdates", batch.toList());
        if (session_generation_ != generation) return;
    }

    for (const auto& batch : pendingNotebooks) {
        invokeApply("applyNotebookUpdates", batch.toList(), true);
        if (session_generation_ != generation) return;
    }

    for (const auto& batch : pendingDeletedNotebooks) {
        invokeApply("applyDeletedNotebookUpdates", batch.toList(), true);
        if (session_generation_ != generation) return;
    }

    for (const auto& batch : pendingBlocks) {
        invokeApply("applyBlockUpdates", batch.toList());
        if (session_generation_ != generation) return;
    }

    applying_incoming_snapshots_ = false;
    emit applyingIncomingSnapshotsChanged();
    emit incomingSnapshotsApplied();

    if (debugEnabled) {
        qInfo() << "[SYNC_PROFILE] SyncInboundCoordinator::flushPendingIncomingSnapshots end"
                << "totalBatches=" << totalBatches
                << "elapsed_ms=" << flushTimer.elapsed();
    }
    network::write_sync_trace(QStringLiteral("inbound_flush_done"), {
        {QStringLiteral("totalBatches"), totalBatches},
        {QStringLiteral("elapsedMs"), debugEnabled ? static_cast<int>(flushTimer.elapsed()) : -1},
    });
}

void SyncInboundCoordinator::resetPendingIncomingSnapshots() {
    ++session_generation_;
    flush_timer_.stop();
    flush_pending_queued_ = false;
    pending_pages_.clear();
    pending_deleted_pages_.clear();
    pending_notebooks_.clear();
    pending_deleted_notebooks_.clear();
    pending_attachments_.clear();
    pending_blocks_.clear();
    if (applying_incoming_snapshots_) {
        applying_incoming_snapshots_ = false;
        emit applyingIncomingSnapshotsChanged();
    }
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

    QElapsedTimer timer;
    const auto debugEnabled = inboundSyncDebugEnabled();
    if (debugEnabled) {
        timer.start();
    }

    const auto invoked = QMetaObject::invokeMethod(
        data_store_,
        methodName,
        Qt::DirectConnection,
        Q_ARG(QVariantList, batch));
    if (debugEnabled) {
        qInfo() << "[SYNC_PROFILE] SyncInboundCoordinator::invokeApply"
                << "method=" << methodName
                << "count=" << batch.size()
                << "invoked=" << invoked
                << "elapsed_ms=" << timer.elapsed();
    }
    if (!invoked && !optional) {
        qWarning() << "SYNC: missing inbound apply method" << methodName;
    }
    return invoked;
}

} // namespace zinc::ui
