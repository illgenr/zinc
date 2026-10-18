#pragma once

#include <QObject>
#include <QHash>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

namespace zinc::ui {

class SyncOutboundCoordinator : public QObject {
    Q_OBJECT

public:
    explicit SyncOutboundCoordinator(QObject* parent = nullptr);

    [[nodiscard]] QObject* dataStore() const;
    void setDataStore(QObject* store);

    [[nodiscard]] QString workspaceId() const;
    void setWorkspaceId(const QString& workspaceId);

    [[nodiscard]] bool syncing() const;
    void setSyncing(bool syncing);

    [[nodiscard]] int peerCount() const;
    void setPeerCount(int peerCount);

    [[nodiscard]] bool localAutoSyncEnabled() const;
    void setLocalAutoSyncEnabled(bool enabled);

    [[nodiscard]] bool remoteAutoSyncEnabled() const;
    void setRemoteAutoSyncEnabled(bool enabled);

    [[nodiscard]] bool pairingFlowActive() const;
    void setPairingFlowActive(bool active);

    [[nodiscard]] bool applyingIncomingSnapshots() const;
    void setApplyingIncomingSnapshots(bool applying);

    Q_INVOKABLE void notifyLocalContentChanged();
    Q_INVOKABLE void requestManualSync();
    Q_INVOKABLE void handlePeerConnected(const QString& deviceId);
    Q_INVOKABLE void handlePeerManifestReceived(const QVariantMap& manifest);
    Q_INVOKABLE void handleContentPatchRejected();
    Q_INVOKABLE void noteIncomingSnapshotsApplied(const QString& reason = QStringLiteral("incoming-batch"));
    Q_INVOKABLE void flushPendingSend();
    Q_INVOKABLE void resetSessionState();

signals:
    void sendPageSnapshotRequested(const QString& jsonPayload);

private:
    struct CursorState {
        QString at;
        QString id;
    };

    struct PageSentState {
        QString content;
        QString updated_at;
    };

    [[nodiscard]] bool shouldScheduleLiveSnapshot() const;
    // Re-arms a live send blocked only by an incoming apply or the echo window; returns
    // false when the block is something else (pairing) and the send should stay dropped.
    bool deferForEchoWindow();
    void deferUntilEchoWindowEnds();
    [[nodiscard]] bool canAttemptSend() const;
    [[nodiscard]] int debounceIntervalMs() const;
    [[nodiscard]] int minIntervalMs() const;

    void scheduleSend(bool full, const QString& reason);
    void sendLocalSnapshotCoalesced(bool full, const QString& reason);
    void sendManifest();
    void sendLocalSnapshotFiltered(const QVariantList& peerPageManifest,
                                   const QVariantList& peerAttachmentManifest);
    void sendLocalSnapshot(bool full);
    void drainPendingSend();
    void stopTimers();

    QVariantList invokeList(const char* methodName) const;
    QVariantList invokeList(const char* methodName, const QVariant& arg1) const;
    QVariantList invokeList(const char* methodName, const QVariant& arg1, const QVariant& arg2) const;
    void invokeVoidList(const char* methodName, const QVariantList& arg) const;
    QVariantMap advanceCursor(const QVariantList& items,
                              const CursorState& cursor,
                              const QString& cursorAtField,
                              const QString& idField) const;
    QVariantMap buildPayloadBase(bool full) const;
    QString computeContentPatch(const QString& baseMarkdown, const QString& targetMarkdown) const;

protected:
    [[nodiscard]] virtual qint64 currentTimeMs() const;

    QPointer<QObject> data_store_;
    QString workspace_id_;
    bool syncing_ = false;
    int peer_count_ = 0;
    bool local_auto_sync_enabled_ = true;
    bool remote_auto_sync_enabled_ = false;
    bool pairing_flow_active_ = false;
    bool applying_incoming_snapshots_ = false;
    bool resend_after_pairing_ = false;
    bool echo_deferred_send_ = false;

    CursorState pages_cursor_;
    CursorState deleted_pages_cursor_;
    CursorState notebooks_cursor_;
    CursorState deleted_notebooks_cursor_;
    CursorState attachments_cursor_;

    int max_snapshot_payload_bytes_ = 512 * 1024;
    int realtime_snapshot_debounce_ms_ = 1;
    int fallback_snapshot_debounce_ms_ = 200;
    int realtime_snapshot_min_interval_ms_ = 5;
    int fallback_snapshot_min_interval_ms_ = 400;
    int full_snapshot_reconnect_interval_ms_ = 15000;
    int remote_echo_suppress_ms_ = 900;
    qint64 remote_echo_suppress_until_ms_ = 0;
    qint64 last_outgoing_snapshot_sent_at_ms_ = 0;
    bool outgoing_snapshot_in_flight_ = false;
    bool outgoing_snapshot_pending_ = false;
    bool outgoing_snapshot_pending_full_ = false;
    QString outgoing_snapshot_pending_reason_;

    QVariantList last_local_manifest_;
    QVariantList last_local_attachment_manifest_;
    QHash<QString, PageSentState> last_sent_by_page_id_;
    QHash<QString, qint64> full_snapshot_sent_at_by_device_id_;

    QTimer debounce_timer_;
    QTimer rate_limit_timer_;
};

} // namespace zinc::ui
