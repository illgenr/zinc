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

namespace zinc::ui {

class DataStore;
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

    [[nodiscard]] QVariantMap statusSnapshot() const;
    [[nodiscard]] QVariantMap detailedStatus() const;

    void shutdown(int timeoutMs = 5000);

signals:
    void pendingRequestsChanged();

private:
    struct PeerRetryState {
        int attempt = 0;
        qint64 nextAttemptMs = 0;
    };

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
    QTimer reconnect_timer_;
    QTimer expiry_timer_;
};

} // namespace zinc::ui
