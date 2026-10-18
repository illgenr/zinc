#include "ui/controllers/SyncOutboundCoordinator.hpp"

#include "ui/SnapshotBuilder.hpp"
#include "ui/TextDiff.hpp"
#include "network/sync_trace.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QMetaObject>

#include <algorithm>

namespace zinc::ui {

namespace {

QString json_string(const QVariantMap& payload) {
    return QString::fromUtf8(QJsonDocument::fromVariant(payload).toJson(QJsonDocument::Compact));
}

// Order-independent fingerprint of a deletion list, advertised in the manifest so a peer
// holding the same deletions can skip re-sending them on every connection.
QString deletion_digest(const QVariantList& deletions, const QString& idField) {
    QStringList entries;
    entries.reserve(deletions.size());
    for (const auto& value : deletions) {
        const auto entry = value.toMap();
        entries.append(entry.value(idField).toString() + QLatin1Char('\t') +
                       entry.value(QStringLiteral("deletedAt")).toString());
    }
    entries.sort();
    return QString::fromLatin1(
        QCryptographicHash::hash(entries.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha1).toHex());
}

// Deletions to send a peer: none when its advertised digest matches ours. Peers that predate
// digests send none, so they keep receiving the full list.
QVariantList deletions_missing_from_peer(const QVariantList& local,
                                         const QString& idField,
                                         const QVariantMap& peerManifest,
                                         const QString& digestField) {
    const auto peerDigest = peerManifest.value(digestField).toString();
    return !peerDigest.isEmpty() && peerDigest == deletion_digest(local, idField)
        ? QVariantList{}
        : local;
}

} // namespace

SyncOutboundCoordinator::SyncOutboundCoordinator(QObject* parent)
    : QObject(parent) {
    debounce_timer_.setSingleShot(true);
    connect(&debounce_timer_, &QTimer::timeout, this, [this]() {
        sendLocalSnapshotCoalesced(false, QStringLiteral("timer"));
    });

    rate_limit_timer_.setSingleShot(true);
    connect(&rate_limit_timer_, &QTimer::timeout, this, [this]() {
        if (!outgoing_snapshot_pending_) {
            return;
        }
        const auto nextFull = outgoing_snapshot_pending_full_;
        const auto nextReason = outgoing_snapshot_pending_reason_;
        outgoing_snapshot_pending_ = false;
        outgoing_snapshot_pending_full_ = false;
        outgoing_snapshot_pending_reason_.clear();
        sendLocalSnapshotCoalesced(nextFull, QStringLiteral("rate-limit:") + nextReason);
    });
}

QObject* SyncOutboundCoordinator::dataStore() const {
    return data_store_;
}

void SyncOutboundCoordinator::setDataStore(QObject* store) {
    data_store_ = store;
}

QString SyncOutboundCoordinator::workspaceId() const {
    return workspace_id_;
}

void SyncOutboundCoordinator::setWorkspaceId(const QString& workspaceId) {
    workspace_id_ = workspaceId;
}

bool SyncOutboundCoordinator::syncing() const {
    return syncing_;
}

void SyncOutboundCoordinator::setSyncing(bool syncing) {
    syncing_ = syncing;
    if (!syncing_) {
        stopTimers();
    }
}

int SyncOutboundCoordinator::peerCount() const {
    return peer_count_;
}

void SyncOutboundCoordinator::setPeerCount(int peerCount) {
    peer_count_ = peerCount;
}

bool SyncOutboundCoordinator::localAutoSyncEnabled() const {
    return local_auto_sync_enabled_;
}

void SyncOutboundCoordinator::setLocalAutoSyncEnabled(bool enabled) {
    if (local_auto_sync_enabled_ == enabled) {
        return;
    }
    local_auto_sync_enabled_ = enabled;
    if (!enabled) {
        stopTimers();
        return;
    }
    notifyLocalContentChanged();
}

bool SyncOutboundCoordinator::remoteAutoSyncEnabled() const {
    return remote_auto_sync_enabled_;
}

void SyncOutboundCoordinator::setRemoteAutoSyncEnabled(bool enabled) {
    remote_auto_sync_enabled_ = enabled;
}

bool SyncOutboundCoordinator::pairingFlowActive() const {
    return pairing_flow_active_;
}

void SyncOutboundCoordinator::setPairingFlowActive(bool active) {
    if (pairing_flow_active_ == active) {
        return;
    }

    pairing_flow_active_ = active;
    if (active) {
        resend_after_pairing_ =
            resend_after_pairing_ ||
            debounce_timer_.isActive() ||
            rate_limit_timer_.isActive() ||
            outgoing_snapshot_pending_;
        stopTimers();
        return;
    }

    if (resend_after_pairing_ && local_auto_sync_enabled_) {
        resend_after_pairing_ = false;
        notifyLocalContentChanged();
    }
}

bool SyncOutboundCoordinator::applyingIncomingSnapshots() const {
    return applying_incoming_snapshots_;
}

void SyncOutboundCoordinator::setApplyingIncomingSnapshots(bool applying) {
    applying_incoming_snapshots_ = applying;
}

void SyncOutboundCoordinator::notifyLocalContentChanged() {
    if (!local_auto_sync_enabled_) {
        return;
    }
    network::write_sync_trace(QStringLiteral("outbound_schedule"), {
        {QStringLiteral("reason"), QStringLiteral("local_content_changed")},
    });
    scheduleSend(false, QStringLiteral("schedule"));
}

void SyncOutboundCoordinator::requestManualSync() {
    sendLocalSnapshotCoalesced(false, QStringLiteral("manual"));
}

void SyncOutboundCoordinator::handlePeerConnected(const QString& deviceId) {
    if (pairing_flow_active_) {
        return;
    }

    const auto id = deviceId.trimmed();
    const auto nowMs = currentTimeMs();
    const auto lastFullSnapshotAt = full_snapshot_sent_at_by_device_id_.value(id, 0);
    const auto withinDeltaWindow =
        !id.isEmpty() &&
        lastFullSnapshotAt > 0 &&
        (nowMs - lastFullSnapshotAt) < full_snapshot_reconnect_interval_ms_;
    if (withinDeltaWindow) {
        sendLocalSnapshotCoalesced(false, QStringLiteral("peer-connected-delta"));
        return;
    }

    if (!id.isEmpty()) {
        full_snapshot_sent_at_by_device_id_.insert(id, nowMs);
    }
    pages_cursor_ = {};
    deleted_pages_cursor_ = {};
    notebooks_cursor_ = {};
    deleted_notebooks_cursor_ = {};
    attachments_cursor_ = {};
    sendManifest();
}

void SyncOutboundCoordinator::handlePeerManifestReceived(const QVariantMap& manifest) {
    if (pairing_flow_active_) {
        return;
    }
    sendLocalSnapshotFiltered(manifest);
}

void SyncOutboundCoordinator::handleContentPatchRejected() {
    if (pairing_flow_active_) {
        return;
    }
    // Local content diverged from a peer's patch base. Re-exchange manifests so
    // the peer responds with full content for the diverged pages.
    sendManifest();
}

void SyncOutboundCoordinator::noteIncomingSnapshotsApplied(const QString&) {
    remote_echo_suppress_until_ms_ = currentTimeMs() + remote_echo_suppress_ms_;
    // Local edits queued before or during the apply are deferred to the end of the echo
    // window rather than dropped; an echo finds no pending pages and sends nothing.
    const bool localSendQueued =
        echo_deferred_send_ ||
        debounce_timer_.isActive() ||
        (outgoing_snapshot_pending_ && !outgoing_snapshot_pending_reason_.contains(QStringLiteral("manual")));
    echo_deferred_send_ = false;
    debounce_timer_.stop();
    if (rate_limit_timer_.isActive() && !outgoing_snapshot_pending_reason_.contains(QStringLiteral("manual"))) {
        rate_limit_timer_.stop();
    }
    if (!outgoing_snapshot_pending_reason_.contains(QStringLiteral("manual"))) {
        outgoing_snapshot_pending_ = false;
        outgoing_snapshot_pending_full_ = false;
        outgoing_snapshot_pending_reason_.clear();
    }
    if (localSendQueued) {
        deferUntilEchoWindowEnds();
    }
}

void SyncOutboundCoordinator::flushPendingSend() {
    if (debounce_timer_.isActive()) {
        debounce_timer_.stop();
        sendLocalSnapshotCoalesced(false, QStringLiteral("timer"));
    }
    if (rate_limit_timer_.isActive()) {
        rate_limit_timer_.stop();
        if (outgoing_snapshot_pending_) {
            const auto nextFull = outgoing_snapshot_pending_full_;
            const auto nextReason = outgoing_snapshot_pending_reason_;
            outgoing_snapshot_pending_ = false;
            outgoing_snapshot_pending_full_ = false;
            outgoing_snapshot_pending_reason_.clear();
            sendLocalSnapshotCoalesced(nextFull, QStringLiteral("rate-limit:") + nextReason);
        }
    }
}

void SyncOutboundCoordinator::resetSessionState() {
    stopTimers();
    pages_cursor_ = {};
    deleted_pages_cursor_ = {};
    notebooks_cursor_ = {};
    deleted_notebooks_cursor_ = {};
    attachments_cursor_ = {};
    last_local_manifest_.clear();
    last_local_attachment_manifest_.clear();
    last_sent_by_page_id_.clear();
    full_snapshot_sent_at_by_device_id_.clear();
    remote_echo_suppress_until_ms_ = 0;
    last_outgoing_snapshot_sent_at_ms_ = 0;
    resend_after_pairing_ = false;
    echo_deferred_send_ = false;
}

bool SyncOutboundCoordinator::shouldScheduleLiveSnapshot() const {
    return !pairing_flow_active_ &&
           !applying_incoming_snapshots_ &&
           currentTimeMs() >= remote_echo_suppress_until_ms_;
}

bool SyncOutboundCoordinator::deferForEchoWindow() {
    if (pairing_flow_active_) {
        return false;
    }
    if (applying_incoming_snapshots_) {
        // noteIncomingSnapshotsApplied() arms the deferred send once the apply finishes.
        echo_deferred_send_ = true;
        return true;
    }
    if (currentTimeMs() < remote_echo_suppress_until_ms_) {
        deferUntilEchoWindowEnds();
        return true;
    }
    return false;
}

void SyncOutboundCoordinator::deferUntilEchoWindowEnds() {
    const auto remainingMs = remote_echo_suppress_until_ms_ - currentTimeMs();
    debounce_timer_.start(static_cast<int>(std::max<qint64>(1, remainingMs)));
}

bool SyncOutboundCoordinator::canAttemptSend() const {
    return data_store_ &&
           syncing_ &&
           peer_count_ > 0 &&
           !workspace_id_.isEmpty();
}

int SyncOutboundCoordinator::debounceIntervalMs() const {
    return local_auto_sync_enabled_ && remote_auto_sync_enabled_
        ? realtime_snapshot_debounce_ms_
        : fallback_snapshot_debounce_ms_;
}

int SyncOutboundCoordinator::minIntervalMs() const {
    return local_auto_sync_enabled_ && remote_auto_sync_enabled_
        ? realtime_snapshot_min_interval_ms_
        : fallback_snapshot_min_interval_ms_;
}

qint64 SyncOutboundCoordinator::currentTimeMs() const {
    return QDateTime::currentMSecsSinceEpoch();
}

void SyncOutboundCoordinator::scheduleSend(bool full, const QString& reason) {
    if (!shouldScheduleLiveSnapshot()) {
        deferForEchoWindow();
        return;
    }

    if (full) {
        sendLocalSnapshotCoalesced(true, reason);
        return;
    }

    debounce_timer_.start(debounceIntervalMs());
}

void SyncOutboundCoordinator::sendLocalSnapshotCoalesced(bool full, const QString& reason) {
    if (!canAttemptSend()) {
        return;
    }

    const auto wantFull = full;
    const auto why = reason.isEmpty() ? QStringLiteral("unspecified") : reason;
    const auto manualRequest = why.contains(QStringLiteral("manual"));

    if (!manualRequest && !wantFull && !shouldScheduleLiveSnapshot()) {
        deferForEchoWindow();
        return;
    }

    if (outgoing_snapshot_in_flight_) {
        outgoing_snapshot_pending_ = true;
        outgoing_snapshot_pending_full_ = outgoing_snapshot_pending_full_ || wantFull;
        outgoing_snapshot_pending_reason_ = why;
        return;
    }

    const auto nowMs = currentTimeMs();
    const auto minInterval = minIntervalMs();
    const auto elapsedMs = last_outgoing_snapshot_sent_at_ms_ > 0
        ? (nowMs - last_outgoing_snapshot_sent_at_ms_)
        : minInterval;
    if (elapsedMs < minInterval) {
        outgoing_snapshot_pending_ = true;
        outgoing_snapshot_pending_full_ = outgoing_snapshot_pending_full_ || wantFull;
        outgoing_snapshot_pending_reason_ = why;
        rate_limit_timer_.start(std::max(1, minInterval - static_cast<int>(elapsedMs)));
        return;
    }

    outgoing_snapshot_in_flight_ = true;
    last_outgoing_snapshot_sent_at_ms_ = nowMs;
    try {
        sendLocalSnapshot(wantFull);
    } catch (...) {
        outgoing_snapshot_in_flight_ = false;
        throw;
    }
    outgoing_snapshot_in_flight_ = false;
    drainPendingSend();
}

void SyncOutboundCoordinator::sendManifest() {
    if (!canAttemptSend()) {
        return;
    }

    last_local_manifest_ = invokeList("getPageManifest");
    last_local_attachment_manifest_ = invokeList("getAttachmentManifest");

    QVariantMap payload{
        {QStringLiteral("v"), 3},
        {QStringLiteral("workspaceId"), workspace_id_},
        {QStringLiteral("manifestOnly"), true},
        {QStringLiteral("pageManifest"), last_local_manifest_},
        {QStringLiteral("attachmentManifest"), last_local_attachment_manifest_},
        {QStringLiteral("deletedPagesDigest"),
         deletion_digest(invokeList("getDeletedPagesForSync"), QStringLiteral("pageId"))},
        {QStringLiteral("deletedNotebooksDigest"),
         deletion_digest(invokeList("getDeletedNotebooksForSync"), QStringLiteral("notebookId"))},
        {QStringLiteral("pages"), QVariantList{}},
    };
    emit sendPageSnapshotRequested(json_string(payload));
}

void SyncOutboundCoordinator::sendLocalSnapshotFiltered(const QVariantMap& peerManifest) {
    if (!canAttemptSend() || applying_incoming_snapshots_) {
        return;
    }

    const auto pages = invokeList("getPagesForSyncFiltered",
                                  peerManifest.value(QStringLiteral("pageManifest")).toList());
    // The full deletion lists still advance the delta cursors below even when not sent.
    const auto deletedPages = invokeList("getDeletedPagesForSync");
    const auto notebooks = invokeList("getNotebooksForSync");
    const auto deletedNotebooks = invokeList("getDeletedNotebooksForSync");
    const auto attachments = invokeList("getAttachmentsForSyncFiltered",
                                        peerManifest.value(QStringLiteral("attachmentManifest")).toList());

    last_sent_by_page_id_.clear();

    QHash<QString, PageSentState> contentByPageId;
    for (const auto& value : pages) {
        const auto page = value.toMap();
        const auto pageId = page.value(QStringLiteral("pageId")).toString();
        if (pageId.isEmpty()) {
            continue;
        }
        contentByPageId.insert(pageId, {
            .content = page.value(QStringLiteral("contentMarkdown")).toString(),
            .updated_at = page.value(QStringLiteral("updatedAt")).toString(),
        });
    }

    SnapshotBuilder builder;
    const auto payloads = builder.buildChunkedPayloads(
        buildPayloadBase(true),
        {
            {QStringLiteral("pages"), pages},
            {QStringLiteral("deletedPages"),
             deletions_missing_from_peer(deletedPages, QStringLiteral("pageId"),
                                         peerManifest, QStringLiteral("deletedPagesDigest"))},
            {QStringLiteral("notebooks"), notebooks},
            {QStringLiteral("deletedNotebooks"),
             deletions_missing_from_peer(deletedNotebooks, QStringLiteral("notebookId"),
                                         peerManifest, QStringLiteral("deletedNotebooksDigest"))},
            {QStringLiteral("attachments"), attachments},
        },
        true,
        max_snapshot_payload_bytes_);

    for (const auto& payloadValue : payloads) {
        const auto payload = payloadValue.toMap();
        const auto chunkPages = payload.value(QStringLiteral("pages")).toList();
        for (const auto& chunkValue : chunkPages) {
            const auto page = chunkValue.toMap();
            const auto pageId = page.value(QStringLiteral("pageId")).toString();
            if (!pageId.isEmpty() && contentByPageId.contains(pageId)) {
                last_sent_by_page_id_.insert(pageId, contentByPageId.value(pageId));
            }
        }
        emit sendPageSnapshotRequested(json_string(payload));
    }

    if (!last_local_manifest_.isEmpty()) {
        const auto next = advanceCursor(last_local_manifest_, pages_cursor_, QStringLiteral("updatedAt"), QStringLiteral("pageId"));
        pages_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!deletedPages.isEmpty()) {
        const auto next = advanceCursor(deletedPages, deleted_pages_cursor_, QStringLiteral("deletedAt"), QStringLiteral("pageId"));
        deleted_pages_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!notebooks.isEmpty()) {
        const auto next = advanceCursor(notebooks, notebooks_cursor_, QStringLiteral("updatedAt"), QStringLiteral("notebookId"));
        notebooks_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!deletedNotebooks.isEmpty()) {
        const auto next = advanceCursor(deletedNotebooks, deleted_notebooks_cursor_, QStringLiteral("deletedAt"), QStringLiteral("notebookId"));
        deleted_notebooks_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    const auto attachmentSource = !last_local_attachment_manifest_.isEmpty()
        ? last_local_attachment_manifest_
        : attachments;
    if (!attachmentSource.isEmpty()) {
        const auto next = advanceCursor(attachmentSource, attachments_cursor_, QStringLiteral("updatedAt"), QStringLiteral("attachmentId"));
        attachments_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
}

void SyncOutboundCoordinator::sendLocalSnapshot(bool full) {
    if (!canAttemptSend()) {
        return;
    }

    network::write_sync_trace(QStringLiteral("snapshot_build_start"), {
        {QStringLiteral("full"), full},
    });

    const auto pages = full
        ? invokeList("getPagesForSync")
        : invokeList("getPendingPagesForSync");
    const auto deletedPages = full
        ? invokeList("getDeletedPagesForSync")
        : invokeList("getDeletedPagesForSyncSince", deleted_pages_cursor_.at, deleted_pages_cursor_.id);
    const auto notebooks = full
        ? invokeList("getNotebooksForSync")
        : invokeList("getNotebooksForSyncSince", notebooks_cursor_.at, notebooks_cursor_.id);
    const auto deletedNotebooks = full
        ? invokeList("getDeletedNotebooksForSync")
        : invokeList("getDeletedNotebooksForSyncSince", deleted_notebooks_cursor_.at, deleted_notebooks_cursor_.id);
    QVariantList attachments = full
        ? invokeList("getAttachmentsForSync")
        : invokeList("getAttachmentsForSyncSince", attachments_cursor_.at, attachments_cursor_.id);

    SnapshotBuilder builder;
    if (!full) {
        const auto neededIds = builder.collectAttachmentIdsFromPages(pages);
        if (!neededIds.isEmpty()) {
            const auto byIds = invokeList("getAttachmentsByIds", neededIds);
            const auto notYetSent = builder.filterAttachmentsNotYetSent(
                byIds,
                attachments_cursor_.at,
                attachments_cursor_.id,
                QStringLiteral("updatedAt"),
                QStringLiteral("attachmentId"));
            attachments = builder.mergeAttachments(attachments, notYetSent);
        }
    }

    if (!full &&
        pages.isEmpty() &&
        deletedPages.isEmpty() &&
        notebooks.isEmpty() &&
        deletedNotebooks.isEmpty() &&
        attachments.isEmpty()) {
        return;
    }

    if (full) {
        last_sent_by_page_id_.clear();
    }

    QHash<QString, PageSentState> contentByPageId;
    for (const auto& value : pages) {
        const auto page = value.toMap();
        const auto pageId = page.value(QStringLiteral("pageId")).toString();
        if (pageId.isEmpty()) {
            continue;
        }
        contentByPageId.insert(pageId, {
            .content = page.value(QStringLiteral("contentMarkdown")).toString(),
            .updated_at = page.value(QStringLiteral("updatedAt")).toString(),
        });
    }

    const auto payloads = builder.buildChunkedPayloads(
        buildPayloadBase(full),
        {
            {QStringLiteral("pages"), pages},
            {QStringLiteral("deletedPages"), deletedPages},
            {QStringLiteral("notebooks"), notebooks},
            {QStringLiteral("deletedNotebooks"), deletedNotebooks},
            {QStringLiteral("attachments"), attachments},
        },
        full,
        max_snapshot_payload_bytes_);

    for (const auto& payloadValue : payloads) {
        const auto payload = payloadValue.toMap();
        const auto chunkPages = payload.value(QStringLiteral("pages")).toList();
        for (const auto& chunkValue : chunkPages) {
            const auto page = chunkValue.toMap();
            const auto pageId = page.value(QStringLiteral("pageId")).toString();
            if (!pageId.isEmpty() && contentByPageId.contains(pageId)) {
                last_sent_by_page_id_.insert(pageId, contentByPageId.value(pageId));
            }
        }
        network::write_sync_trace(QStringLiteral("snapshot_built"), {
            {QStringLiteral("full"), payload.value(QStringLiteral("full")).toBool()},
            {QStringLiteral("pages"), chunkPages.size()},
            {QStringLiteral("attachments"), payload.value(QStringLiteral("attachments")).toList().size()},
            {QStringLiteral("bytes"), json_string(payload).toUtf8().size()},
        });
        emit sendPageSnapshotRequested(json_string(payload));
        if (!full && !chunkPages.isEmpty()) {
            invokeVoidList("markPendingPagesSynced", chunkPages);
        }
    }

    if (full && !pages.isEmpty()) {
        const auto next = advanceCursor(pages, pages_cursor_, QStringLiteral("updatedAt"), QStringLiteral("pageId"));
        pages_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!deletedPages.isEmpty()) {
        const auto next = advanceCursor(deletedPages, deleted_pages_cursor_, QStringLiteral("deletedAt"), QStringLiteral("pageId"));
        deleted_pages_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!notebooks.isEmpty()) {
        const auto next = advanceCursor(notebooks, notebooks_cursor_, QStringLiteral("updatedAt"), QStringLiteral("notebookId"));
        notebooks_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!deletedNotebooks.isEmpty()) {
        const auto next = advanceCursor(deletedNotebooks, deleted_notebooks_cursor_, QStringLiteral("deletedAt"), QStringLiteral("notebookId"));
        deleted_notebooks_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
    if (!attachments.isEmpty()) {
        const auto next = advanceCursor(attachments, attachments_cursor_, QStringLiteral("updatedAt"), QStringLiteral("attachmentId"));
        attachments_cursor_ = {next.value(QStringLiteral("cursorAt")).toString(), next.value(QStringLiteral("cursorId")).toString()};
    }
}

void SyncOutboundCoordinator::drainPendingSend() {
    if (!outgoing_snapshot_pending_) {
        return;
    }

    const auto nextFull = outgoing_snapshot_pending_full_;
    const auto nextReason = outgoing_snapshot_pending_reason_;
    outgoing_snapshot_pending_ = false;
    outgoing_snapshot_pending_full_ = false;
    outgoing_snapshot_pending_reason_.clear();
    QMetaObject::invokeMethod(
        this,
        [this, nextFull, nextReason]() {
            sendLocalSnapshotCoalesced(nextFull, QStringLiteral("drain:") + nextReason);
        },
        Qt::QueuedConnection);
}

void SyncOutboundCoordinator::stopTimers() {
    debounce_timer_.stop();
    rate_limit_timer_.stop();
    outgoing_snapshot_pending_ = false;
    outgoing_snapshot_pending_full_ = false;
    outgoing_snapshot_pending_reason_.clear();
}

QVariantList SyncOutboundCoordinator::invokeList(const char* methodName) const {
    if (!data_store_) {
        return {};
    }
    QVariantList result;
    const bool invoked = QMetaObject::invokeMethod(
        data_store_,
        methodName,
        Qt::DirectConnection,
        Q_RETURN_ARG(QVariantList, result));
    return invoked ? result : QVariantList{};
}

QVariantList SyncOutboundCoordinator::invokeList(const char* methodName, const QVariant& arg1) const {
    if (!data_store_) {
        return {};
    }
    QVariantList result;
    const bool invoked = QMetaObject::invokeMethod(
        data_store_,
        methodName,
        Qt::DirectConnection,
        Q_RETURN_ARG(QVariantList, result),
        Q_ARG(QVariantList, arg1.toList()));
    return invoked ? result : QVariantList{};
}

QVariantList SyncOutboundCoordinator::invokeList(const char* methodName,
                                                 const QVariant& arg1,
                                                 const QVariant& arg2) const {
    if (!data_store_) {
        return {};
    }
    QVariantList result;
    const bool invoked = QMetaObject::invokeMethod(
        data_store_,
        methodName,
        Qt::DirectConnection,
        Q_RETURN_ARG(QVariantList, result),
        Q_ARG(QString, arg1.toString()),
        Q_ARG(QString, arg2.toString()));
    return invoked ? result : QVariantList{};
}

void SyncOutboundCoordinator::invokeVoidList(const char* methodName, const QVariantList& arg) const {
    if (!data_store_) {
        return;
    }
    QMetaObject::invokeMethod(
        data_store_,
        methodName,
        Qt::DirectConnection,
        Q_ARG(QVariantList, arg));
}

QVariantMap SyncOutboundCoordinator::advanceCursor(const QVariantList& items,
                                                   const CursorState& cursor,
                                                   const QString& cursorAtField,
                                                   const QString& idField) const {
    SnapshotBuilder builder;
    return builder.advanceCursorFrom(items, cursor.at, cursor.id, cursorAtField, idField);
}

QVariantMap SyncOutboundCoordinator::buildPayloadBase(bool full) const {
    SnapshotBuilder builder;
    return builder.buildPayloadBase(workspace_id_, {{QStringLiteral("full"), full}});
}

QString SyncOutboundCoordinator::computeContentPatch(const QString& baseMarkdown,
                                                     const QString& targetMarkdown) const {
    TextDiff diff;
    return diff.computeContentPatch(baseMarkdown, targetMarkdown);
}

} // namespace zinc::ui
