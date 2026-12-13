#pragma once

#include "network/sync_manager.hpp"
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QList>
#include <QThreadPool>
#include <QTimer>
#include <QHash>
#include <QSet>
#include <QVariantList>
#include <map>
#include <optional>

#include "ui/controllers/sync_presence.hpp"

class QSettings;

namespace zinc::ui {

class DataStore;
struct ParsedPageSnapshot;
class SyncInboundCoordinator;
class SyncOutboundCoordinator;

/**
 * SyncController - Controller for sync functionality.
 */
class SyncController : public QObject {
    Q_OBJECT
    
    Q_PROPERTY(bool documentTransferBusy READ documentTransferBusy NOTIFY documentTransferBusyChanged)
    // True only for transfers worth offering Cancel on: manual batches and large (chunked) copies.
    // Quiet automatic batches of small files, such as those started by editing a file page, are excluded.
    Q_PROPERTY(bool documentTransferCancelable READ documentTransferCancelable NOTIFY documentTransferBusyChanged)
    Q_PROPERTY(bool syncing READ isSyncing NOTIFY syncingChanged)
    Q_PROPERTY(QObject* dataStore READ dataStore WRITE setDataStore NOTIFY dataStoreChanged)
    Q_PROPERTY(bool applyIncomingEnabled READ applyIncomingEnabled WRITE setApplyIncomingEnabled NOTIFY applyIncomingEnabledChanged)
    Q_PROPERTY(bool applyingIncomingSnapshots READ applyingIncomingSnapshots NOTIFY applyingIncomingSnapshotsChanged)
    Q_PROPERTY(bool syncActivity READ syncActivity NOTIFY syncActivityChanged)
    Q_PROPERTY(bool syncEnabled READ syncEnabled WRITE setSyncEnabled NOTIFY syncEnabledChanged)
    Q_PROPERTY(bool localAutoSyncEnabled READ localAutoSyncEnabled WRITE setLocalAutoSyncEnabled NOTIFY localAutoSyncEnabledChanged)
    Q_PROPERTY(bool pairingFlowActive READ pairingFlowActive WRITE setPairingFlowActive NOTIFY pairingFlowActiveChanged)
    Q_PROPERTY(int peerCount READ peerCount NOTIFY peerCountChanged)
    Q_PROPERTY(QStringList peers READ peers NOTIFY peersChanged)
    Q_PROPERTY(bool configured READ isConfigured NOTIFY configuredChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(QVariantList discoveredPeers READ discoveredPeers NOTIFY discoveredPeersChanged)
    Q_PROPERTY(bool remoteAutoSyncEnabled READ remoteAutoSyncEnabled NOTIFY remotePresenceChanged)
    Q_PROPERTY(QString remoteCursorPageId READ remoteCursorPageId NOTIFY remotePresenceChanged)
    Q_PROPERTY(int remoteCursorBlockIndex READ remoteCursorBlockIndex NOTIFY remotePresenceChanged)
    Q_PROPERTY(int remoteCursorPos READ remoteCursorPos NOTIFY remotePresenceChanged)
    Q_PROPERTY(QVariantList remoteCursors READ remoteCursors NOTIFY remotePresenceChanged)
    
public:
    explicit SyncController(QObject* parent = nullptr);
    explicit SyncController(DataStore* dataStore, QObject* parent = nullptr);
    ~SyncController() override;

    void setIdentitySettingsPath(const QString& path);
    [[nodiscard]] QString identitySettingsPath() const;
    void setBindAddress(const QHostAddress& address);
    [[nodiscard]] QHostAddress bindAddress() const;
    void setPreferredPort(std::optional<uint16_t> port);
    [[nodiscard]] std::optional<uint16_t> preferredPort() const;
    void setAllowPortFallback(bool allow);
    [[nodiscard]] bool allowPortFallback() const;
    void setDiscoveryEnabled(bool enabled);
    [[nodiscard]] bool discoveryEnabled() const;
    void setDiscoveryBackend(const QString& backend);
    void setSyncEnabledInMemory(bool enabled);

    [[nodiscard]] QString localDeviceId() const;
    [[nodiscard]] QString localPublicKeyFingerprint() const;
    [[nodiscard]] QString peerPublicKeyFingerprint(const QString& deviceId) const;
    [[nodiscard]] QVariantList connectedPeersInfo() const;
    [[nodiscard]] network::SyncManager* syncManager() const { return sync_manager_.get(); }
    
    [[nodiscard]] bool isSyncing() const;
    [[nodiscard]] QObject* dataStore() const;
    void setDataStore(QObject* store);
    [[nodiscard]] bool applyIncomingEnabled() const;
    void setApplyIncomingEnabled(bool enabled);
    [[nodiscard]] bool applyingIncomingSnapshots() const;
    [[nodiscard]] bool syncActivity() const;
    // Master switch (Settings > Sync > Enable sync). Off stops sync like --no-sync: no listener,
    // no peer connections, no discovery; startSync() refuses until it is turned back on.
    [[nodiscard]] bool syncEnabled() const;
    void setSyncEnabled(bool enabled);
    [[nodiscard]] bool localAutoSyncEnabled() const;
    void setLocalAutoSyncEnabled(bool enabled);
    [[nodiscard]] bool pairingFlowActive() const;
    void setPairingFlowActive(bool active);
    [[nodiscard]] int peerCount() const;
    [[nodiscard]] QStringList peers() const;
    [[nodiscard]] bool isConfigured() const;
    // The legacy sync workspace name: sent on the wire for clients released before paired-device
    // trust, never shown and never used to decide who may sync.
    [[nodiscard]] QString legacyWorkspaceName() const;
    [[nodiscard]] QString deviceName() const;
    [[nodiscard]] QVariantList discoveredPeers() const;
    [[nodiscard]] bool remoteAutoSyncEnabled() const;
    [[nodiscard]] QString remoteCursorPageId() const;
    [[nodiscard]] int remoteCursorBlockIndex() const;
    [[nodiscard]] int remoteCursorPos() const;
    [[nodiscard]] QVariantList remoteCursors() const;
    
    // C++ only (tests and start-up): configure with an explicit legacy workspace name.
    bool configure(const QString& legacyWorkspaceName, const QString& deviceName);
    bool configureTransient(const QString& legacyWorkspaceName, const QString& deviceName);
    bool configureTransientEphemeral(const QString& legacyWorkspaceName, const QString& deviceName);
    Q_INVOKABLE bool saveIdentity(const QString& deviceName);
    Q_INVOKABLE void setDeviceName(const QString& deviceName);
    // Configures with the stored legacy name, migrating or generating one when none is stored,
    // and starts sync. Fails only when the settings cannot be written or sync cannot start.
    Q_INVOKABLE bool tryAutoStart(const QString& defaultDeviceName);
    Q_INVOKABLE bool startSync();
    Q_INVOKABLE void stopSync();
    Q_INVOKABLE void shutdownWorkspaceSession();
    Q_INVOKABLE void connectToPeer(const QString& deviceId,
                                   const QString& host,
                                   int port);
    Q_INVOKABLE void connectToHost(const QString& host);
    Q_INVOKABLE void connectToHostWithPort(const QString& host, int port);
    Q_INVOKABLE bool requestDevicePairing(const QString& deviceId,
                                          const QString& host,
                                          int port);
    // Pair with a device known only by a network name (hostname, Tailscale MagicDNS name or IP).
    // Its ID comes from the Hello; pairingHostResolved reports it before the request is sent.
    Q_INVOKABLE bool requestDevicePairingByHost(const QString& host, int port);
    Q_INVOKABLE void sendPairingResponse(const QString& deviceId,
                                         bool accepted,
                                         const QString& reason);
    Q_INVOKABLE QString requestDirectShare(const QString& deviceId,
                                           const QString& host,
                                           int port,
                                           const QString& userName);
    // Share request to a device known only by a network name; its id comes from the Hello.
    Q_INVOKABLE QString requestDirectShareByHost(const QString& host,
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
    Q_INVOKABLE QString peerUserName(const QString& deviceId) const;
    Q_INVOKABLE void sendPageSnapshot(const QString& jsonPayload);
    Q_INVOKABLE void flushPendingIncomingSnapshots();
    Q_INVOKABLE void resetPendingIncomingSnapshots();
    Q_INVOKABLE void notifyLocalContentChanged();
    Q_INVOKABLE void requestManualSync();
    Q_INVOKABLE int sendWorkspaceDocument(const QString& documentId, bool keepBoth = false);
    Q_INVOKABLE bool sendAllWorkspaceVersions();
    [[nodiscard]] bool documentTransferBusy() const;
    [[nodiscard]] bool documentTransferCancelable() const;
    Q_INVOKABLE void cancelDocumentTransfers();
    Q_INVOKABLE void flushPendingSend();
    Q_INVOKABLE void resetSyncSessionState();
    Q_INVOKABLE void sendPresence(const QString& pageId,
                                  int blockIndex,
                                  int cursorPos,
                                  bool autoSyncEnabled,
                                  const QString& titlePreview = QString());

signals:
    void documentTransferBusyChanged();
    // kind is "outgoing" (a copy this device sends) or "incoming"; message is translated.
    void documentCopyStatus(const QString& documentId, const QString& message, const QString& kind);
    void documentBatchStatus(const QString& message);
    void syncingChanged();
    void dataStoreChanged();
    void applyIncomingEnabledChanged();
    void applyingIncomingSnapshotsChanged();
    void syncActivityChanged();
    void syncEnabledChanged();
    void localAutoSyncEnabledChanged();
    void pairingFlowActiveChanged();
    void peerCountChanged();
    void peersChanged();
    void configuredChanged();
    void deviceNameChanged();
    void discoveredPeersChanged();
    void peerDiscovered(const QString& deviceId,
                        const QString& deviceName,
                        const QString& host,
                        int port);
    void peerConnected(const QString& deviceName);
    void peerDisconnected(const QString& deviceName);
    void peerHelloReceived(const QString& deviceId,
                           const QString& deviceName,
                           const QString& host,
                           int port);
    void peerIdentityMismatch(const QString& expectedDeviceId,
                              const QString& actualDeviceId,
                              const QString& deviceName,
                              const QString& host,
                              int port);
    void peerSchemaMismatch(const QString& deviceId,
                            int remoteDbSchemaVersion,
                            int localDbSchemaVersion,
                            const QString& deviceName,
                            const QString& host,
                            int port);
    void peerClientVersionIncompatible(const QString& deviceId,
                                       const QString& remoteClientVersion,
                                       const QString& localClientVersion,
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
                                const QString& userName);
    void pairingResponseReceived(const QString& deviceId,
                                 bool accepted,
                                 const QString& reason);
    void pairingHostResolved(const QString& host,
                             int port,
                             const QString& deviceId,
                             const QString& deviceName);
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
                              int port,
                              const QString& userName);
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
    // A paired peer unpaired (or blocked) this device; the local pairing has been removed.
    void pairingRemovedByPeer(const QString& deviceId, const QString& deviceName);
    // An unpaired peer refused this device because it has this device blocked.
    void blockedByPeer(const QString& deviceId, const QString& deviceName);
    void error(const QString& message);
    // Something worth telling the user about while sync carries on; never a failure.
    void warning(const QString& message);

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
    void init();
    std::unique_ptr<QSettings> makeIdentitySettings() const;
    bool configureInternal(const QString& legacyWorkspaceName,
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
    QString identity_settings_path_;
    QHostAddress bind_address_{QHostAddress::Any};
    std::optional<uint16_t> preferred_port_;
    bool allow_port_fallback_ = true;
    QThreadPool snapshot_parse_pool_;
    QTimer sync_activity_hold_timer_;
    bool configured_ = false;
    QString workspace_name_;
    QString device_name_;
    QVariantList discovered_peers_;
    // Peer legacy names learned this session, written to paired_devices.workspace_id once the
    // device is paired (a pairing response can arrive before the row is saved).
    std::map<Uuid, QString> observed_legacy_names_;
    void syncPeerLegacyNames();
    QHash<QString, int> discovered_peer_failure_counts_;
    std::map<Uuid, SyncPresence> remote_presences_;
    QPointer<QObject> data_store_;
    QList<QMetaObject::Connection> datastore_connections_;
    quint64 datastore_binding_generation_ = 0;
    QPointer<SyncInboundCoordinator> inbound_coordinator_;
    QPointer<SyncOutboundCoordinator> outbound_coordinator_;
    bool apply_incoming_enabled_ = true;
    bool sync_enabled_ = true;
    bool local_auto_sync_enabled_ = true;
    bool pairing_flow_active_ = false;
    struct PendingDocumentReceipt {
        Uuid peer;
        QString documentId;
        QString hash;
        QString session;
        QPointer<network::Connection> connection;
        QTimer* timer;
        QByteArray payload;
        int offset = 0;
        bool chunked = false, offering = false;
    };
    struct IncomingDocumentTransfer {
        Uuid peer;
        QString token, documentId, hash, session, payloadHash;
        QPointer<network::Connection> connection;
        QTimer* timer;
        QByteArray payload;
        int total;
    };
    struct DocumentBatch {
        QString token, session, active;
        QStringList remaining, failures;
        QHash<QString, QString> names;
        std::vector<Uuid> targets;
        int total = 0, completed = 0, failed = 0, unchanged = 0;
        bool activeFailed = false, activeSent = false;
        bool automatic = false;
    };
    std::optional<DocumentBatch> document_batch_;
    // Automatic document sync: local document changes and newly ready document peers start a
    // quiet Send-changes batch while local auto sync is enabled.
    QTimer document_auto_sync_timer_;
    bool document_auto_sync_pending_ = false;
    // Retries after an automatic batch had failures, e.g. a peer busy with its own batch.
    int document_auto_sync_retries_ = 0;
    QSet<QString> document_auto_sync_peers_;
    void scheduleAutomaticDocumentSync();
    void runAutomaticDocumentSync();
    void noteDocumentPeersForAutomaticSync();
    bool startDocumentBatch(bool automatic);
    int sendDocumentCopy(const QString& documentId, bool keepBoth);
    void scheduleDocumentBatch();
    void advanceDocumentBatch();
    std::optional<IncomingDocumentTransfer> incoming_document_transfer_;
    void handleDocumentOffer(const Uuid& peer, const QByteArray& payload);
    bool sendOfferedDocument(const QString& token);
    void handleDocumentChunk(const Uuid& peer, const QByteArray& payload);
    // status is the translated summary ("Incoming copy cancelled"); documentOutcome is the receipt code.
    void finishIncomingDocumentTransfer(bool accepted, const QString& status, const QString& documentOutcome = {});
    QHash<QString, PendingDocumentReceipt> pending_document_receipts_;
    // status is the translated summary ("Copy received"); detail is a receipt outcome code.
    void finishDocumentReceipt(const QString& transferId, bool received, const QString& status, const QString& detail = {});
    quint64 snapshot_session_generation_ = 0;
    int pending_snapshot_parses_ = 0;
    bool sync_activity_hold_ = false;
    bool notified_sync_activity_ = false;

    struct PendingDevicePairingRequest {
        Uuid device_id;
        bool sent = false;
        QString host;
        int port = 0;
        // Requested by network name: device_id is a placeholder until the Hello names the
        // device, and the name is saved as the preferred endpoint.
        bool by_host = false;
    };
    void rememberAcceptedPairing(const PendingDevicePairingRequest& request);
    std::optional<PendingDevicePairingRequest> pending_device_pairing_request_;
    struct PendingDirectShareRequest {
        Uuid device_id;
        QString channel_id;
        QString user_name;
        bool sent = false;
        bool by_host = false;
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
