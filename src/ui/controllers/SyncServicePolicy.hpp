#pragma once

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

namespace zinc::ui {

class DataStore;
class ShareContactService;
class SyncController;

/**
 * SyncPolicyConfig - Runtime configuration for headless/service sync policy.
 */
struct SyncPolicyConfig {
    bool enabled = false;
    QString deviceName;
    QString bindAddress = QStringLiteral("0.0.0.0");
    int port = 47888;
    bool allowPortFallback = false;
    bool discovery = false;
    QString discoveryBackend;
    bool autoSync = true;
    int reconnectMinMs = 5000;
    int reconnectMaxMs = 60000;
    int pairingRequestTtlSec = 300;
    int maxPendingPairings = 32;
    QString incomingDirectShares = QStringLiteral("reject"); // "reject" | "queue"
    // Name shared contacts see for this device's user; empty uses DataStore::currentUserName().
    QString userName;
    QString stateDir;
};

/**
 * PendingPeerRequest - Bounded, expiring queue item for pairing/approval/direct-share requests.
 */
struct PendingPeerRequest {
    QString kind; // "pairing" | "approval" | "direct-share"
    QString deviceId;
    QString deviceName;
    QString host;
    QString userName;
    QString publicKeyFingerprint;
    QString shareChannelId;
    int port = 0;
    QDateTime receivedAt;
    QDateTime expiresAt;
};

/**
 * SyncServicePolicy - Headless lifecycle, trust, reconnect, and admin policy for SyncController.
 */
class SyncServicePolicy : public QObject {
    Q_OBJECT

public:
    SyncServicePolicy(DataStore* store,
                      SyncController* controller,
                      SyncPolicyConfig config,
                      QObject* parent = nullptr);
    ~SyncServicePolicy() override;

    bool start(QString* error = nullptr);

    QVariantList listPendingRequests();
    bool approvePendingRequest(const QString& deviceId,
                               const QString& expectedFingerprint,
                               QString* error = nullptr);
    bool rejectPendingRequest(const QString& deviceId,
                              bool block,
                              const QString& reason,
                              QString* error = nullptr);
    bool requestPairing(const QString& host,
                        int port,
                        const QString& deviceId,
                        QString* error = nullptr);
    bool unpairDevice(const QString& deviceId, QString* error = nullptr);
    bool unblockDevice(const QString& deviceId, QString* error = nullptr);
    void triggerSyncNow();

    // Contact sharing: asks the user at host:port to become a shared contact. Their device id
    // comes from the Hello when deviceId is empty. Returns the new share channel id.
    QString requestShare(const QString& host,
                         int port,
                         const QString& deviceId,
                         QString* error = nullptr);
    [[nodiscard]] QVariantList listShareContacts() const;
    [[nodiscard]] QVariantList listOutgoingShareRequests() const;
    bool removeShareContact(const QString& contactId, QString* error = nullptr);
    [[nodiscard]] QString shareUserName() const;
    [[nodiscard]] ShareContactService* shareService() const { return share_service_; }

    [[nodiscard]] QVariantMap statusSnapshot() const;
    [[nodiscard]] QVariantMap detailedStatus() const;

    void shutdown(int timeoutMs = 5000);

signals:
    void pendingRequestsChanged();
    void outgoingShareRequestsChanged();

private:
    struct PeerRetryState {
        int attempt = 0;
        qint64 nextAttemptMs = 0;
    };
    struct OutgoingShareRequest {
        QString channelId;
        QString host;
        int port = 0;
        QString deviceId;
        QString state; // "pending" | "accepted" | "rejected" | "blocked"
        QString reason;
        QDateTime requestedAt;
    };

    void reconnectEndpoint(const QString& retryKey,
                           bool connected,
                           qint64 nowMs,
                           const std::function<void()>& connectFn);
    void onDirectShareResponse(const QString& deviceId,
                               const QString& deviceName,
                               const QString& userName,
                               bool accepted,
                               bool blocked,
                               const QString& reason,
                               const QString& shareChannelId,
                               const QString& host,
                               int port);

    void connectPolicySignals();
    void disconnectPolicySignals();
    void sendHeadlessPresence();
    void resetPeerBackoff(const QString& deviceId);
    void setPeerCooldown(const QString& deviceId, qint64 cooldownMs);
    void onReconnectTick();
    void enqueuePendingRequest(PendingPeerRequest request);
    void pruneExpiredRequests();
    void loadPendingRequests();
    void savePendingRequests() const;
    [[nodiscard]] QString pendingPairingsFilePath() const;
    [[nodiscard]] QVariantList pendingRequestsVariantList() const;
    [[nodiscard]] static QVariantMap pendingRequestToMap(const PendingPeerRequest& req);

    QPointer<DataStore> store_;
    QPointer<SyncController> controller_;
    SyncPolicyConfig config_;
    QList<QMetaObject::Connection> policy_connections_;
    QList<PendingPeerRequest> pending_requests_;
    QHash<QString, PeerRetryState> peer_retry_state_;
    QList<OutgoingShareRequest> outgoing_share_requests_;
    ShareContactService* share_service_ = nullptr;
    QTimer reconnect_timer_;
    QTimer expiry_timer_;
};

} // namespace zinc::ui
