#pragma once

#include "core/types.hpp"
#include "core/result.hpp"
#include "network/discovery.hpp"
#include "network/transport.hpp"
#include "crypto/keys.hpp"
#include <QObject>
#include <QByteArray>
#include <QJsonObject>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

#ifndef ZINC_DB_SCHEMA_VERSION
#define ZINC_DB_SCHEMA_VERSION 16
#endif

namespace zinc::network {

/**
 * SyncState - State of synchronization with a peer.
 */
enum class SyncState {
    Idle,
    Connecting,
    Syncing,
    Streaming,
    Error
};

/**
 * PeerConnection - Manages a connection to a single peer.
 */
struct PeerConnection {
    Uuid device_id;
    std::unique_ptr<Connection> connection;
    SyncState sync_state = SyncState::Idle;
    Timestamp last_sync;
    int retry_count = 0;
    bool initiated_by_us = false;
    bool hello_received = false;
    bool document_protocol_supported = false;
    bool document_receipts_supported = false;
    bool document_chunks_supported = false;
    bool document_offers_supported = false;
    bool document_tombstones_supported = false;
    bool approved = true;
    // Our Hello went out. Inbound connections (and outbound ones by host) wait for the peer's
    // Hello first, so they can echo a legacy peer's workspace name.
    bool hello_sent = false;
    // The legacy workspace name the peer's Hello carried, and whether it sent `pairedTrust`.
    QString remote_workspace_name;
    bool remote_paired_trust = false;
    // Legacy workspace name to answer this peer's pairing request with.
    QString pairing_request_workspace;
    // When true, the peers_ map key is a temporary placeholder and may be rekeyed
    // to the real remoteId after Hello (e.g. inbound connections or manual hostname connect).
    bool allow_rekey_on_hello = false;
    // Pairing bootstrap connections must not become sync-approved until pairing is accepted.
    bool pairing_only = false;
    // An accepted pairing response crossed this pairing-only connection, so it has done its job.
    bool pairing_accepted = false;
    QString device_name;
    QString user_name;
    QHostAddress host;
    uint16_t port = 0;
    // Latest manifest received while awaiting approval, replayed once the peer is approved.
    std::optional<std::pair<QByteArray, QJsonObject>> deferred_manifest;
};

/**
 * SyncManager - Manages synchronization with multiple peers.
 *
 * Responsibilities:
 * - Discovery of peers via mDNS
 * - Connection management (connect, reconnect, disconnect)
 * - Snapshot sync protocol coordination
 * - Change propagation
 */
class SyncManager : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool syncing READ isSyncing NOTIFY syncingChanged)
    Q_PROPERTY(int connectedPeerCount READ connectedPeerCount NOTIFY peersChanged)

public:
    explicit SyncManager(QObject* parent = nullptr);
    ~SyncManager() override;

    /**
     * Initialize with our identity. legacy_workspace_name only fills the wire fields legacy
     * clients compare (Hello `ws`, discovery `ws`); an empty one is replaced by a generated name.
     */
    void initialize(const crypto::KeyPair& identity,
                   const QString& legacy_workspace_name,
                   const QString& device_name,
                   const Uuid& device_id,
                   const QString& user_name = {});

    /**
     * Start discovery and listening for connections.
     */
    Q_INVOKABLE bool start(uint16_t port = 0,
                           const QHostAddress& bindAddress = QHostAddress::Any,
                           bool allowFallbackPort = true);

    void setDiscoveryEnabled(bool enabled);
    [[nodiscard]] bool discoveryEnabled() const { return discovery_enabled_; }
    void setDiscoveryBackend(const QString& backend);
    [[nodiscard]] QString discoveryBackend() const { return discovery_backend_; }

    /**
     * Stop all sync activity.
     */
    Q_INVOKABLE void stop();
    [[nodiscard]] quint64 sessionGeneration() const { return session_generation_; }

    /**
     * Connect to a specific peer.
     */
    Q_INVOKABLE void connectToPeer(const Uuid& device_id);

    /**
     * Connect to a peer directly using endpoint info.
     */
    void connectToEndpoint(const Uuid& device_id,
                           const QHostAddress& host,
                           uint16_t port,
                           bool allow_rekey_on_hello = false,
                           bool pairing_only = false);

    /**
     * Connect to a peer using a hostname (e.g., Tailscale MagicDNS).
     */
    void connectToEndpoint(const Uuid& device_id,
                           const QString& host,
                           uint16_t port,
                           bool allow_rekey_on_hello = false,
                           bool pairing_only = false);

    /**
     * Approve or reject an incoming connection after Hello.
     * When rejected, the connection is closed and removed.
     */
    void approvePeer(const Uuid& device_id, bool approved);

    /**
     * Pairing protocol (explicit, over secure transport).
     */
    void sendPairingRequest(const Uuid& device_id);
    // Name the peer announced in its Hello; empty when unknown.
    [[nodiscard]] QString peerDeviceName(const Uuid& device_id) const;
    // User name the peer announced in its Hello; empty when unknown.
    [[nodiscard]] QString peerUserName(const Uuid& device_id) const;
    void sendPairingResponse(const Uuid& device_id,
                             bool accepted,
                             const QString& reason);
    bool sendDirectShareRequest(const Uuid& device_id,
                                const QString& share_channel_id,
                                const QString& user_name);
    bool sendDirectShareResponse(const Uuid& device_id,
                                 const QString& share_channel_id,
                                 const QString& user_name,
                                 bool accepted,
                                 bool blocked,
                                 const QString& reason);
    bool sendDirectSharePayload(const Uuid& device_id,
                                const QString& share_channel_id,
                                const std::vector<uint8_t>& payload);

    void setTrustedPeerIds(const std::set<Uuid>& device_ids);

    /**
     * Last seen legacy workspace name of each paired device, echoed in the Hello sent when
     * dialing it so that a legacy client accepts the connection.
     */
    void setPeerLegacyNames(const std::map<Uuid, QString>& names);
    [[nodiscard]] QString peerLegacyName(const Uuid& device_id) const;
    [[nodiscard]] QString legacyWorkspaceName() const { return workspace_name_; }

    // How long an inbound connection waits for the peer's Hello before sending its own.
    static constexpr int HELLO_WAIT_MS = 3000;
    void setHelloWaitMs(int ms) { hello_wait_ms_ = ms; }

    /**
     * Explicitly unpaired peers: their connections are dropped at Hello without
     * an approval prompt, and any existing connection is disconnected.
     */
    void setBlockedPeerIds(const std::set<Uuid>& device_ids);

    /**
     * Notify a connected peer that we unpaired it, so it can remove its side
     * of the pairing and stop reconnecting.
     */
    void sendUnpair(const Uuid& device_id);

    void setCompatibilityInfo(const QString& client_version,
                              int db_schema_version);

    // Opt in before start only when a document receiver is installed.
    // Disabled by default; callers install a staged receiver before opting in.
    bool setDocumentTransferEnabled(bool enabled);
    [[nodiscard]] bool peerSupportsDocuments(const Uuid& device_id) const;
    [[nodiscard]] std::vector<Uuid> documentPeerIds() const;
    bool sendDocumentPayload(const Uuid& device_id, const QByteArray& payload);
    bool setDocumentOffersEnabled(bool enabled);
    [[nodiscard]] bool peerSupportsDocumentOffers(const Uuid& device_id) const;
    bool sendDocumentOffer(const Uuid& device_id, const QByteArray& payload);
    // Deletion tombstones travel as payloads only to peers that advertise them.
    bool setDocumentTombstonesEnabled(bool enabled);
    [[nodiscard]] bool peerSupportsDocumentTombstones(const Uuid& device_id) const;
    bool setDocumentChunksEnabled(bool enabled);
    [[nodiscard]] bool peerSupportsDocumentChunks(const Uuid& device_id) const;
    bool sendDocumentChunk(const Uuid& device_id, const QByteArray& payload);
    static constexpr int DOCUMENT_CHUNK_BYTES = 64 * 1024;
    static constexpr int MAX_DOCUMENT_CHUNK_MESSAGE_BYTES = 96 * 1024;
    bool setDocumentReceiptsEnabled(bool enabled);
    [[nodiscard]] bool peerSupportsDocumentReceipts(const Uuid& device_id) const;
    [[nodiscard]] Connection* documentConnection(const Uuid& device_id) const;
    bool sendDocumentReceipt(const Uuid& device_id, const QByteArray& payload);
    static constexpr int MAX_DOCUMENT_PAYLOAD_BYTES = 512 * 1024;

    /**
     * Disconnect from a peer.
     */
    Q_INVOKABLE void disconnectFromPeer(const Uuid& device_id);

    [[nodiscard]] bool isSyncing() const { return syncing_; }
    [[nodiscard]] int connectedPeerCount() const;
    [[nodiscard]] std::vector<Uuid> connectedPeerIds() const;
    [[nodiscard]] bool isPeerConnected(const Uuid& device_id) const;
    // True once the peer's Hello arrived, approved or not: pairing messages travel on unapproved links.
    [[nodiscard]] bool isPeerReadyForPairing(const Uuid& device_id) const;
    [[nodiscard]] uint16_t listeningPort() const;
    [[nodiscard]] QHostAddress listeningAddress() const;
    [[nodiscard]] const Uuid& deviceId() const { return device_id_; }
    [[nodiscard]] static QString formatPublicKeyFingerprint(const crypto::PublicKey& key);
    [[nodiscard]] QString localPublicKeyFingerprint() const;
    [[nodiscard]] QString peerPublicKeyFingerprint(const Uuid& device_id) const;
    [[nodiscard]] QString peerHost(const Uuid& device_id) const;
    [[nodiscard]] uint16_t peerPort(const Uuid& device_id) const;
    [[nodiscard]] DiscoveryService* discovery() { return discovery_.get(); }

    class LoopbackSyncTransport* loopbackTransport() const { return loopback_transport_; }
    void attachLoopbackTransport(class LoopbackSyncTransport* transport);
    void receiveLoopbackPeerConnected(const Uuid& device_id);
    void receiveLoopbackPeerDisconnected(const Uuid& device_id);
    void receiveLoopbackMessage(const Uuid& peer_id,
                                const QString& peer_device_name,
                                MessageType type,
                                const std::vector<uint8_t>& payload);

signals:
    void syncingChanged();
    void peersChanged();
    void peerConnected(const Uuid& device_id);
    void peerDisconnected(const Uuid& device_id);
    void peerDiscovered(const PeerInfo& peer);
    // A connection opened under a placeholder ID (manual hostname connect) now belongs to the
    // device it reached. Emitted (queued) before that device's peerHelloReceived.
    void peerRekeyed(const Uuid& placeholder_id, const Uuid& device_id);
    void peerHelloReceived(const Uuid& device_id,
                           const QString& device_name,
                           const QString& host,
                           uint16_t port);
    // A trusted peer's legacy workspace name, seen in its Hello, discovery record or pairing
    // response. Emitted only when it differs from the known name.
    void peerLegacyNameObserved(const Uuid& device_id, const QString& legacy_name);
    void peerIdentityMismatch(const Uuid& expected_device_id,
                              const Uuid& actual_device_id,
                              const QString& device_name,
                              const QString& host,
                              uint16_t port);
    void peerSchemaMismatch(const Uuid& device_id,
                            int remote_db_schema_version,
                            int local_db_schema_version,
                            const QString& device_name,
                            const QString& host,
                            uint16_t port);
    // The peer runs a different Zinc major version: sync was refused and the connection dropped.
    void peerClientVersionIncompatible(const Uuid& device_id,
                                       const QString& remote_client_version,
                                       const QString& local_client_version,
                                       const QString& device_name,
                                       const QString& host,
                                       uint16_t port);
    // The peer runs a different Zinc minor version (or did not report a readable one), or sent no
    // schema metadata: sync continues. Patch differences are not reported.
    void peerClientVersionMismatch(const Uuid& device_id,
                                   const QString& remote_client_version,
                                   const QString& local_client_version,
                                   const QString& device_name,
                                   const QString& host,
                                   uint16_t port);
    void peerApprovalRequired(const Uuid& device_id,
                              const QString& device_name,
                              const QString& host,
                              uint16_t port,
                              const QString& user_name = {});
    void peerUnpaired(const Uuid& device_id);
    void pairingRequestReceived(const Uuid& device_id,
                                const QString& device_name,
                                const QString& host,
                                uint16_t port,
                                const QString& user_name = {});
    void pairingResponseReceived(const Uuid& device_id,
                                 bool accepted,
                                 const QString& reason);
    void directShareRequestReceived(const Uuid& device_id,
                                    const QString& device_name,
                                    const QString& user_name,
                                    const QString& host,
                                    uint16_t port,
                                    const QString& share_channel_id);
    void directShareResponseReceived(const Uuid& device_id,
                                     const QString& device_name,
                                     const QString& user_name,
                                     bool accepted,
                                     bool blocked,
                                     const QString& reason,
                                     const QString& share_channel_id,
                                     const QString& host,
                                     uint16_t port);
    void directSharePayloadReceived(const Uuid& device_id,
                                    const QString& share_channel_id,
                                    const QByteArray& payload);
    void pageSnapshotReceived(const QByteArray& payload,
                              const QJsonObject& parsed,
                              const Uuid& peer_id,
                              const QString& peer_device_name);
    void presenceReceived(const Uuid& peer_id, const QByteArray& payload);
    void documentChunkReceived(const Uuid& peer_id, const QByteArray& payload);
    void documentReceiptReceived(const Uuid& peer_id, const QByteArray& payload);
    void documentOfferReceived(const Uuid& peer_id, const QByteArray& payload);
    void documentPayloadReceived(const Uuid& peer_id, const QByteArray& payload);
    void error(const QString& message);
    // Something worth telling the user about while sync carries on; never a failure.
    void warning(const QString& message);

private slots:
    void onPeerDiscovered(const PeerInfo& peer);
    void onPeerLost(const Uuid& device_id);
    void onNewConnection(QTcpSocket* socket);
    void onConnectionConnected();
    void onConnectionDisconnected();
    void onConnectionStateChanged(Connection::State state);
    void onMessageReceived(MessageType type, const std::vector<uint8_t>& payload);

private:
    std::unique_ptr<DiscoveryService> discovery_;
    std::unique_ptr<TransportServer> server_;
    std::map<Uuid, std::unique_ptr<PeerConnection>> peers_;

    crypto::KeyPair identity_{};
    QString workspace_name_;
    Uuid device_id_;
    QString device_name_;
    QString user_name_;
    QString client_version_;
    int db_schema_version_ = ZINC_DB_SCHEMA_VERSION;
    bool document_transfer_enabled_ = false;
    bool document_receipts_enabled_ = false;
    bool document_chunks_enabled_ = false;
    bool document_offers_enabled_ = false;
    bool document_tombstones_enabled_ = false;

    quint64 session_generation_ = 0;
    bool syncing_ = false;
    bool started_ = false;
    bool stopping_ = false;
    bool discovery_enabled_ = true;
    QString discovery_backend_;

    // Prevent repeated auto-connect attempts on every discovery heartbeat.
    std::set<Uuid> autoconnect_attempted_;
    std::set<Uuid> trusted_peer_ids_;
    std::set<Uuid> blocked_peer_ids_;
    std::map<Uuid, QString> peer_legacy_names_;
    int hello_wait_ms_ = HELLO_WAIT_MS;
    class LoopbackSyncTransport* loopback_transport_ = nullptr;
    std::set<Uuid> loopback_connected_peer_ids_;

    void bindDiscoverySignals();

    void setupConnection(PeerConnection& peer);
    void sendHello(Connection& conn, const QString& legacy_workspace_name);
    void observePeerLegacyName(const Uuid& device_id, const QString& legacy_name);
    void handleHello(Connection& conn, const std::vector<uint8_t>& payload);
    [[nodiscard]] bool isTrustedPeer(const Uuid& device_id) const;
    // True when an open connection already serves a connect request. A pairing-only connection
    // whose pairing was accepted does not serve a sync connect, so it is closed instead.
    bool hasUsableConnection(const Uuid& device_id, bool pairing_only);
    [[nodiscard]] bool isBlockedPeer(const Uuid& device_id) const;

public:
    void sendPageSnapshot(const std::vector<uint8_t>& payload);
    void sendPresenceUpdate(const std::vector<uint8_t>& payload);
};

} // namespace zinc::network
