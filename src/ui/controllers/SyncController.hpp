#pragma once

#include "network/sync_manager.hpp"
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QQmlEngine>
#include <QHash>
#include <QVariantList>
#include <map>
#include <optional>

#include "ui/controllers/sync_presence.hpp"

namespace zinc::ui {

struct ParsedPageSnapshot;
class SyncInboundCoordinator;
class SyncOutboundCoordinator;

/**
 * SyncController - Controller for sync functionality.
 */
class SyncController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    
    Q_PROPERTY(bool syncing READ isSyncing NOTIFY syncingChanged)
    Q_PROPERTY(QObject* dataStore READ dataStore WRITE setDataStore NOTIFY dataStoreChanged)
    Q_PROPERTY(bool applyIncomingEnabled READ applyIncomingEnabled WRITE setApplyIncomingEnabled NOTIFY applyIncomingEnabledChanged)
    Q_PROPERTY(bool applyingIncomingSnapshots READ applyingIncomingSnapshots NOTIFY applyingIncomingSnapshotsChanged)
    Q_PROPERTY(bool syncActivity READ syncActivity NOTIFY syncActivityChanged)
    Q_PROPERTY(bool localAutoSyncEnabled READ localAutoSyncEnabled WRITE setLocalAutoSyncEnabled NOTIFY localAutoSyncEnabledChanged)
    Q_PROPERTY(bool pairingFlowActive READ pairingFlowActive WRITE setPairingFlowActive NOTIFY pairingFlowActiveChanged)
    Q_PROPERTY(int peerCount READ peerCount NOTIFY peerCountChanged)
    Q_PROPERTY(QStringList peers READ peers NOTIFY peersChanged)
    Q_PROPERTY(bool configured READ isConfigured NOTIFY configuredChanged)
    Q_PROPERTY(QString workspaceId READ workspaceId NOTIFY configuredChanged)
    Q_PROPERTY(QString workspaceName READ workspaceName NOTIFY workspaceNameChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(QVariantList discoveredPeers READ discoveredPeers NOTIFY discoveredPeersChanged)
    Q_PROPERTY(bool remoteAutoSyncEnabled READ remoteAutoSyncEnabled NOTIFY remotePresenceChanged)
    Q_PROPERTY(QString remoteCursorPageId READ remoteCursorPageId NOTIFY remotePresenceChanged)
    Q_PROPERTY(int remoteCursorBlockIndex READ remoteCursorBlockIndex NOTIFY remotePresenceChanged)
    Q_PROPERTY(int remoteCursorPos READ remoteCursorPos NOTIFY remotePresenceChanged)
    Q_PROPERTY(QVariantList remoteCursors READ remoteCursors NOTIFY remotePresenceChanged)
    
public:
    explicit SyncController(QObject* parent = nullptr);
    ~SyncController() override;
    
    [[nodiscard]] bool isSyncing() const;
    [[nodiscard]] QObject* dataStore() const;
    void setDataStore(QObject* store);
    [[nodiscard]] bool applyIncomingEnabled() const;
    void setApplyIncomingEnabled(bool enabled);
    [[nodiscard]] bool applyingIncomingSnapshots() const;
    [[nodiscard]] bool syncActivity() const;
    [[nodiscard]] bool localAutoSyncEnabled() const;
    void setLocalAutoSyncEnabled(bool enabled);
    [[nodiscard]] bool pairingFlowActive() const;
    void setPairingFlowActive(bool active);
    [[nodiscard]] int peerCount() const;
    [[nodiscard]] QStringList peers() const;
    [[nodiscard]] bool isConfigured() const;
    [[nodiscard]] QString workspaceId() const;
    [[nodiscard]] QString workspaceName() const;
    [[nodiscard]] QString deviceName() const;
    [[nodiscard]] QVariantList discoveredPeers() const;
    [[nodiscard]] bool remoteAutoSyncEnabled() const;
    [[nodiscard]] QString remoteCursorPageId() const;
    [[nodiscard]] int remoteCursorBlockIndex() const;
    [[nodiscard]] int remoteCursorPos() const;
    [[nodiscard]] QVariantList remoteCursors() const;
    
    Q_INVOKABLE bool configure(const QString& workspaceId, const QString& deviceName);
    Q_INVOKABLE bool configureTransient(const QString& workspaceId, const QString& deviceName);
    Q_INVOKABLE bool configureTransientEphemeral(const QString& workspaceId, const QString& deviceName);
    Q_INVOKABLE bool saveIdentity(const QString& workspaceId, const QString& deviceName);
    Q_INVOKABLE void setWorkspaceName(const QString& workspaceName);
    Q_INVOKABLE void setDeviceName(const QString& deviceName);
    Q_INVOKABLE bool tryAutoStart(const QString& defaultDeviceName);
    Q_INVOKABLE bool startSync();
    Q_INVOKABLE bool startPairingListener(const QString& defaultDeviceName);
    Q_INVOKABLE void stopSync();
    Q_INVOKABLE void connectToPeer(const QString& deviceId,
                                   const QString& host,
                                   int port);
    Q_INVOKABLE void connectToHost(const QString& host);
    Q_INVOKABLE void connectToHostWithPort(const QString& host, int port);
    Q_INVOKABLE bool requestDevicePairing(const QString& deviceId,
                                          const QString& host,
                                          int port);
    Q_INVOKABLE void sendPairingResponse(const QString& deviceId,
                                         bool accepted,
                                         const QString& reason,
                                         const QString& workspaceId);
    Q_INVOKABLE QString requestDirectShare(const QString& deviceId,
                                           const QString& host,
                                           int port,
                                           const QString& userName);
    Q_INVOKABLE bool respondToDirectShare(const QString& deviceId,
                                          const QString& shareChannelId,
                                          const QString& userName,
                                          bool accepted,
                                          bool blocked,
                                          const QString& reason);
    Q_INVOKABLE void connectDirectSharePeer(const QString& deviceId,
                                            const QString& host,
                                            int port);
    Q_INVOKABLE bool sendDirectSharePayload(const QString& deviceId,
                                            const QString& shareChannelId,
                                            const QString& jsonPayload);
    Q_INVOKABLE void approvePeer(const QString& deviceId, bool approved);
    // Unpair a device: notify it if connected, remove the local pairing, and
    // add it to the persisted blocklist so it cannot reconnect until re-paired.
    Q_INVOKABLE void unpairDevice(const QString& deviceId);
    Q_INVOKABLE int listeningPort() const;
    Q_INVOKABLE bool isPeerConnected(const QString& deviceId) const;
    Q_INVOKABLE void sendPageSnapshot(const QString& jsonPayload);
    Q_INVOKABLE void flushPendingIncomingSnapshots();
    Q_INVOKABLE void resetPendingIncomingSnapshots();
    Q_INVOKABLE void notifyLocalContentChanged();
    Q_INVOKABLE void requestManualSync();
    Q_INVOKABLE void flushPendingSend();
    Q_INVOKABLE void resetSyncSessionState();
    Q_INVOKABLE void sendPresence(const QString& pageId,
                                  int blockIndex,
                                  int cursorPos,
                                  bool autoSyncEnabled,
                                  const QString& titlePreview = QString());

signals:
    void syncingChanged();
    void dataStoreChanged();
    void applyIncomingEnabledChanged();
    void applyingIncomingSnapshotsChanged();
    void syncActivityChanged();
    void localAutoSyncEnabledChanged();
    void pairingFlowActiveChanged();
    void peerCountChanged();
    void peersChanged();
    void configuredChanged();
    void workspaceNameChanged();
    void deviceNameChanged();
    void discoveredPeersChanged();
    void peerDiscovered(const QString& deviceId,
                        const QString& deviceName,
                        const QString& workspaceId,
                        const QString& host,
                        int port);
    void peerConnected(const QString& deviceName);
    void peerDisconnected(const QString& deviceName);
    void peerHelloReceived(const QString& deviceId,
                           const QString& deviceName,
                           const QString& workspaceName,
                           const QString& host,
                           int port);
    void peerIdentityMismatch(const QString& expectedDeviceId,
                              const QString& actualDeviceId,
                              const QString& deviceName,
                              const QString& host,
                              int port);
    void peerWorkspaceMismatch(const QString& deviceId,
                               const QString& remoteWorkspaceId,
                               const QString& localWorkspaceId,
                               const QString& deviceName,
                               const QString& host,
                               int port);
    void peerSchemaMismatch(const QString& deviceId,
                            int remoteDbSchemaVersion,
                            int localDbSchemaVersion,
                            const QString& deviceName,
                            const QString& host,
                            int port);
    void peerClientVersionMismatch(const QString& deviceId,
                                   const QString& remoteClientVersion,
                                   const QString& localClientVersion,
                                   const QString& deviceName,
                                   const QString& host,
                                   int port);
    void pairingRequestReceived(const QString& deviceId,
                                const QString& deviceName,
                                const QString& host,
                                int port,
                                const QString& workspaceId);
    void pairingResponseReceived(const QString& deviceId,
                                 bool accepted,
                                 const QString& reason,
                                 const QString& workspaceId);
    void directShareRequestReceived(const QString& deviceId,
                                    const QString& deviceName,
                                    const QString& userName,
                                    const QString& host,
                                    int port,
                                    const QString& shareChannelId);
    void directShareResponseReceived(const QString& deviceId,
                                     const QString& deviceName,
                                     const QString& userName,
                                     bool accepted,
                                     bool blocked,
                                     const QString& reason,
                                     const QString& shareChannelId,
                                     const QString& host,
                                     int port);
    void directSharePayloadReceived(const QString& deviceId,
                                    const QString& shareChannelId,
                                    const QString& jsonPayload);
    void peerApprovalRequired(const QString& deviceId,
                              const QString& deviceName,
                              const QString& host,
                              int port);
    void pageSnapshotReceived(const QString& jsonPayload);
    // Emitted when a manifest-only snapshot is received. The map contains:
    //   "pageManifest"       QVariantList of {pageId, updatedAt, contentHash}
    //   "attachmentManifest" QVariantList of {attachmentId, updatedAt}
    void peerManifestReceived(const QVariantMap& manifest);
    void pageSnapshotReceivedPages(const QVariantList& pages);
    void blockSnapshotReceivedBlocks(const QVariantList& blocks);
    void deletedPageSnapshotReceivedPages(const QVariantList& deletedPages);
    void attachmentSnapshotReceivedAttachments(const QVariantList& attachments);
    void notebookSnapshotReceivedNotebooks(const QVariantList& notebooks);
    void deletedNotebookSnapshotReceivedNotebooks(const QVariantList& deletedNotebooks);
    void incomingSnapshotsApplied();
    void remotePresenceChanged();
    void error(const QString& message);

private:
    void dispatchParsedPageSnapshot(ParsedPageSnapshot result);
    void beginInboundSyncActivity();
    void finishInboundSyncActivity();
    void holdSyncActivity();
    void notifySyncActivityIfChanged();
private slots:
    void handleIncomingPageSnapshot(const QByteArray& payload, const QJsonObject& parsed);
    void handleIncomingPageSnapshot(const QByteArray& payload,
                                    const QJsonObject& parsed,
                                    const Uuid& peerId,
                                    const QString& peerDeviceName);

private:
    bool configureInternal(const QString& workspaceId,
                           const QString& deviceName,
                           bool persist_settings,
                           bool use_persisted_device_id);
    void sendPendingDirectShareRequest(const Uuid& deviceId);
    bool sendPendingDirectShareResponse(const Uuid& deviceId);
    void sendPendingDevicePairingRequest(const Uuid& deviceId);
    void clearDiscoveredPeerFailures(const QString& deviceId);
    void recordDiscoveredPeerFailure(const QString& deviceId);
    bool removeDiscoveredPeer(const QString& deviceId);
    std::unique_ptr<network::SyncManager> sync_manager_;
    QThreadPool snapshot_parse_pool_;
    QTimer sync_activity_hold_timer_;
    bool configured_ = false;
    QString workspace_name_;
    QString device_name_;
    QVariantList discovered_peers_;
    QHash<QString, int> discovered_peer_failure_counts_;
    std::map<Uuid, SyncPresence> remote_presences_;
    QPointer<QObject> data_store_;
    QPointer<SyncInboundCoordinator> inbound_coordinator_;
    QPointer<SyncOutboundCoordinator> outbound_coordinator_;
    bool apply_incoming_enabled_ = true;
    bool local_auto_sync_enabled_ = true;
    bool pairing_flow_active_ = false;
    int pending_snapshot_parses_ = 0;
    bool sync_activity_hold_ = false;
    bool notified_sync_activity_ = false;

    struct PendingDevicePairingRequest {
        Uuid device_id;
        bool sent = false;
    };
    std::optional<PendingDevicePairingRequest> pending_device_pairing_request_;
    struct PendingDirectShareRequest {
        Uuid device_id;
        QString channel_id;
        QString user_name;
        bool sent = false;
    };
    std::optional<PendingDirectShareRequest> pending_direct_share_request_;
    struct PendingDirectShareResponse {
        Uuid device_id;
        QString host;
        uint16_t port = 0;
        QString channel_id;
        QString user_name;
        QString reason;
        bool accepted = false;
        bool blocked = false;
        bool decision_set = false;
    };
    std::optional<PendingDirectShareResponse> pending_direct_share_response_;
};

} // namespace zinc::ui
