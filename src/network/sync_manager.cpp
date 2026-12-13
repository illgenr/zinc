#include "network/sync_manager.hpp"
#include "network/hello_policy.hpp"
#include "network/loopback_sync_transport.hpp"
#include "network/sync_trace.hpp"
#include <QDebug>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <algorithm>

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

#ifndef ZINC_DB_SCHEMA_VERSION
#define ZINC_DB_SCHEMA_VERSION 16
#endif

namespace zinc::network {

namespace {
bool sync_debug_enabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC");
}

bool sync_discovery_disabled() {
    return qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
}

QByteArray to_bytes(const QJsonObject& obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

std::optional<QJsonObject> parse_object(const std::vector<uint8_t>& payload, QJsonParseError* outErr) {
    const QByteArray bytes(reinterpret_cast<const char*>(payload.data()),
                           static_cast<int>(payload.size()));
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(bytes, &err);
    if (outErr) *outErr = err;
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    return doc.object();
}

QString debug_peer_name(const PeerConnection* peer) {
    if (!peer) {
        return QStringLiteral("<unknown>");
    }
    const auto name = peer->device_name.trimmed();
    if (!name.isEmpty()) {
        return name;
    }
    return QString::fromStdString(peer->device_id.to_string());
}

void emit_peer_connected_later(SyncManager* manager, const Uuid& device_id) {
    QMetaObject::invokeMethod(manager, [manager, device_id, generation = manager->sessionGeneration()]() {
        if (manager->sessionGeneration() != generation) return;
        emit manager->peerConnected(device_id);
    }, Qt::QueuedConnection);
}
} // namespace

SyncManager::SyncManager(QObject* parent)
    : QObject(parent)
    , discovery_(std::make_unique<DiscoveryService>(this))
    , server_(std::make_unique<TransportServer>(this))
    , client_version_(QStringLiteral(ZINC_APP_VERSION))
    , discovery_enabled_(!sync_discovery_disabled())
{
    bindDiscoverySignals();

    connect(server_.get(), &TransportServer::newConnection,
            this, &SyncManager::onNewConnection);
}

void SyncManager::bindDiscoverySignals() {
    if (!discovery_) {
        return;
    }
    connect(discovery_.get(), &DiscoveryService::peerDiscovered,
            this, &SyncManager::onPeerDiscovered);
    // Treat periodic "peer updated" events as presence refresh so that
    // higher layers can update "last seen" and endpoints.
    connect(discovery_.get(), &DiscoveryService::peerUpdated,
            this, &SyncManager::onPeerDiscovered);
    connect(discovery_.get(), &DiscoveryService::peerLost,
            this, &SyncManager::onPeerLost);
}

void SyncManager::setDiscoveryEnabled(bool enabled) {
    discovery_enabled_ = enabled;
}

void SyncManager::setDiscoveryBackend(const QString& backend) {
    const auto normalized = backend.trimmed();
    if (discovery_backend_ == normalized) {
        return;
    }
    discovery_backend_ = normalized;
    if (!started_) {
        if (discovery_) {
            QObject::disconnect(discovery_.get(), nullptr, this, nullptr);
        }
        discovery_ = std::make_unique<DiscoveryService>(
            createDiscoveryBackend(discovery_backend_), this);
        bindDiscoverySignals();
    }
}

void SyncManager::setCompatibilityInfo(const QString& client_version,
                                       int db_schema_version) {
    client_version_ = client_version.trimmed().isEmpty()
        ? QStringLiteral(ZINC_APP_VERSION)
        : client_version.trimmed();
    db_schema_version_ = db_schema_version;
}

SyncManager::~SyncManager() {
    if (loopback_transport_) {
        loopback_transport_->detach(device_id_);
    }
    stop();
}

void SyncManager::initialize(const crypto::KeyPair& identity,
                             const QString& legacy_workspace_name,
                             const QString& device_name,
                             const Uuid& device_id,
                             const QString& user_name) {
    if (!device_id_.is_nil()) stop();
    identity_ = identity;
    // Legacy peers ignore a Hello or discovery record with an empty name, so never send one.
    workspace_name_ = is_valid_legacy_workspace_name(legacy_workspace_name)
        ? legacy_workspace_name.trimmed()
        : generate_legacy_workspace_name();
    device_name_ = device_name;
    user_name_ = user_name.trimmed();
    device_id_ = device_id.is_nil() ? Uuid::generate() : device_id;
    if (loopback_transport_) {
        loopback_transport_->attach(device_id_, device_name_, this);
    }
}

bool SyncManager::start(uint16_t port,
                        const QHostAddress& bindAddress,
                        bool allowFallbackPort) {
    if (started_) return true;

    if (loopback_transport_) {
        loopback_transport_->attach(device_id_, device_name_, this);
        started_ = true;
        syncing_ = true;
        emit syncingChanged();
        return true;
    }
    
    // Start listening for incoming connections
    auto listen_result = server_->listen(port, bindAddress, allowFallbackPort);
    if (listen_result.is_err() && port != 0 && allowFallbackPort) {
        // Fall back to ephemeral port (e.g., if preferred port is in use).
        listen_result = server_->listen(0, bindAddress, allowFallbackPort);
    }
    if (listen_result.is_err()) {
        emit error(QString::fromStdString(listen_result.unwrap_err().message));
        return false;
    }
    
    uint16_t actual_port = listen_result.unwrap();
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: listen port=" << actual_port
                << "bind=" << server_->address().toString()
                << "device_id=" << QString::fromStdString(device_id_.to_string())
                << "workspace_name=" << workspace_name_;
    }

    if (!discovery_enabled_) {
        started_ = true;
        syncing_ = true;
        emit syncingChanged();
        return true;
    }

    // Start advertising our service. The workspace name is only there for legacy clients.
    ServiceInfo info{
        .device_id = device_id_,
        .device_name = device_name_,
        .user_name = user_name_,
        .port = actual_port,
        .public_key_fingerprint = crypto::fingerprint(identity_.public_key),
        .workspace_name = workspace_name_,
        .protocol_version = DiscoveryService::PROTOCOL_VERSION
    };
    
    if (!discovery_->startAdvertising(info)) {
        server_->close();
        return false;
    }
    
    // Start browsing for peers
    if (!discovery_->startBrowsing()) {
        discovery_->stopAdvertising();
        server_->close();
        return false;
    }
    
    started_ = true;
    syncing_ = true;
    emit syncingChanged();
    
    return true;
}

void SyncManager::stop() {
    ++session_generation_;
    if (loopback_transport_) loopback_transport_->detach(device_id_);
    stopping_ = true;
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: stop";
    }

    // Disconnect all peers, but defer Connection destruction until the event loop
    // can finish delivering any in-flight socket signals triggered by disconnect().
    for (auto& [id, peer] : peers_) {
        if (!peer->connection) {
            continue;
        }
        auto* raw = peer->connection.release();
        QObject::disconnect(raw, nullptr, this, nullptr);
        raw->disconnect();
        raw->deleteLater();
    }
    peers_.clear();
    loopback_connected_peer_ids_.clear();
    autoconnect_attempted_.clear();
    
    discovery_->stopBrowsing();
    discovery_->stopAdvertising();
    server_->close();
    
    started_ = false;
    syncing_ = false;
    stopping_ = false;
    emit syncingChanged();
    emit peersChanged();
}

void SyncManager::connectToPeer(const Uuid& device_id) {
    auto peer_info = discovery_->peer(device_id);
    if (!peer_info) {
        emit error(tr("Peer not found"));
        return;
    }
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: connectToPeer device_id=" << QString::fromStdString(device_id.to_string())
                << "host=" << peer_info->host.toString()
                << "port=" << peer_info->port;
    }
    
    if (hasUsableConnection(device_id, false)) {
        return;
    }
    
    // Create new connection
    auto peer = std::make_unique<PeerConnection>();
    peer->device_id = device_id;
    peer->connection = std::make_unique<Connection>(this);
    peer->sync_state = SyncState::Connecting;
    peer->initiated_by_us = true;
    peer->allow_rekey_on_hello = false;
    
    setupConnection(*peer);
    peer->connection->connectToPeer(peer_info->host, peer_info->port, identity_);
    
    peers_[device_id] = std::move(peer);
}

void SyncManager::connectToEndpoint(const Uuid& device_id,
                                    const QHostAddress& host,
                                    uint16_t port,
                                    bool allow_rekey_on_hello,
                                    bool pairing_only) {
    if (device_id.is_nil()) {
        emit error(tr("Invalid peer device ID"));
        return;
    }
    if (device_id == device_id_) {
        return;
    }
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: connectToEndpoint device_id=" << QString::fromStdString(device_id.to_string())
                << "host=" << host.toString()
                << "port=" << port;
    }
    
    if (hasUsableConnection(device_id, pairing_only)) {
        return;
    }
    
    auto peer = std::make_unique<PeerConnection>();
    peer->device_id = device_id;
    peer->connection = std::make_unique<Connection>(this);
    peer->sync_state = SyncState::Connecting;
    peer->initiated_by_us = true;
    peer->approved = true;
    peer->allow_rekey_on_hello = allow_rekey_on_hello;
    peer->pairing_only = pairing_only;
    
    setupConnection(*peer);
    peer->connection->connectToPeer(host, port, identity_);
    
    peers_[device_id] = std::move(peer);
}

void SyncManager::connectToEndpoint(const Uuid& device_id,
                                    const QString& host,
                                    uint16_t port,
                                    bool allow_rekey_on_hello,
                                    bool pairing_only) {
    if (device_id.is_nil()) {
        emit error(tr("Invalid peer device ID"));
        return;
    }
    if (device_id == device_id_) {
        return;
    }
    if (host.trimmed().isEmpty()) {
        emit error(tr("Invalid peer host"));
        return;
    }
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: connectToEndpoint(hostname) device_id=" << QString::fromStdString(device_id.to_string())
                << "host=" << host
                << "port=" << port;
    }

    if (hasUsableConnection(device_id, pairing_only)) {
        return;
    }

    auto peer = std::make_unique<PeerConnection>();
    peer->device_id = device_id;
    peer->connection = std::make_unique<Connection>(this);
    peer->sync_state = SyncState::Connecting;
    peer->initiated_by_us = true;
    peer->approved = true;
    peer->allow_rekey_on_hello = allow_rekey_on_hello;
    peer->pairing_only = pairing_only;

    setupConnection(*peer);
    peer->connection->connectToPeer(host.trimmed(), port, identity_);

    peers_[device_id] = std::move(peer);
}

void SyncManager::approvePeer(const Uuid& device_id, bool approved) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second) {
        return;
    }
    auto& peer = *it->second;
    if (approved) {
        if (peer.approved) {
            return;
        }
        if (!peer.connection || !peer.connection->isConnected() || !peer.hello_received) {
            return;
        }
        if (sync_debug_enabled()) {
            qInfo() << "SYNC: peer approved device_id=" << QString::fromStdString(device_id.to_string());
        }
        peer.approved = true;
        emit_peer_connected_later(this, device_id);
        if (auto manifest = std::exchange(peer.deferred_manifest, std::nullopt)) {
            QMetaObject::invokeMethod(this, [this, generation = session_generation_, device_id,
                                             manifest = std::move(*manifest)]() {
                if (session_generation_ != generation) return;
                const auto it = peers_.find(device_id);
                if (it == peers_.end() || !it->second || !it->second->approved) return;
                emit pageSnapshotReceived(manifest.first, manifest.second, device_id, it->second->device_name);
            }, Qt::QueuedConnection);
        }
        emit peersChanged();
        return;
    }

    if (sync_debug_enabled()) {
        qInfo() << "SYNC: peer rejected device_id=" << QString::fromStdString(device_id.to_string());
    }
    disconnectFromPeer(device_id);
}

void SyncManager::sendPairingRequest(const Uuid& device_id) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->connection || !it->second->connection->isConnected()) {
        emit error(tr("Pairing failed: peer not connected"));
        return;
    }

    // Propose the target's own legacy name (from its Hello): a legacy target then treats the
    // request as one for the workspace it is already in, and keeps its name and other pairings.
    const auto targetName = it->second->remote_workspace_name.trimmed();
    const auto workspace_name = is_valid_legacy_workspace_name(targetName) ? targetName : workspace_name_;
    QJsonObject obj;
    obj["v"] = 3;
    obj["workspaceId"] = workspace_name;
    obj["workspaceProposal"] = workspace_name;
    obj["workspaceDecisionLocked"] = false;
    obj["deviceName"] = device_name_;
    if (!user_name_.isEmpty()) obj["userName"] = user_name_;
    obj["full"] = false;
    obj["pages"] = QJsonArray();
    obj["deletedPages"] = QJsonArray();
    obj["notebooks"] = QJsonArray();
    obj["deletedNotebooks"] = QJsonArray();
    obj["attachments"] = QJsonArray();

    const auto bytes = to_bytes(obj);
    const std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: send pairing request (PagesSnapshot) to" << QString::fromStdString(device_id.to_string())
                << "ws=" << workspace_name;
    }
    it->second->connection->send(MessageType::PagesSnapshot, payload);
}

void SyncManager::sendPairingResponse(const Uuid& device_id,
                                     bool accepted,
                                     const QString& reason) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->connection || !it->second->connection->isConnected()) {
        return;
    }

    // Answer with the requester's proposal (a legacy requester keeps its own name), or with this
    // device's name for a join request (a legacy requester without a name joins it). Accepting
    // never changes this device's name.
    const auto requested = it->second->pairing_request_workspace.trimmed();
    const auto workspace_name = is_valid_legacy_workspace_name(requested) ? requested : workspace_name_;
    QJsonObject obj;
    obj["v"] = 3;
    obj["workspaceId"] = workspace_name;
    obj["workspaceProposal"] = workspace_name;
    obj["workspaceDecisionLocked"] = accepted;
    obj["deviceName"] = device_name_;
    obj["full"] = false;
    obj["pages"] = QJsonArray();
    obj["deletedPages"] = QJsonArray();
    obj["notebooks"] = QJsonArray();
    obj["deletedNotebooks"] = QJsonArray();
    obj["attachments"] = QJsonArray();
    if (!accepted) {
        obj["pairingRejected"] = true;
        obj["pairingRejectReason"] = reason;
    }

    const auto bytes = to_bytes(obj);
    const std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: send pairing response (PagesSnapshot) to" << QString::fromStdString(device_id.to_string())
                << "accepted=" << accepted
                << "ws=" << workspace_name
                << "reason=" << reason;
    }
    if (accepted) {
        it->second->pairing_accepted = true;
        // The requester's own name: what its Hello carried, or this device's name when it had
        // none and asked to join.
        const auto requesterName = it->second->remote_workspace_name.trimmed();
        observePeerLegacyName(device_id,
                              is_valid_legacy_workspace_name(requesterName) ? requesterName : workspace_name_);
    }
    it->second->connection->send(MessageType::PagesSnapshot, payload);
}

bool SyncManager::sendDirectShareRequest(const Uuid& device_id,
                                         const QString& share_channel_id,
                                         const QString& user_name) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->connection ||
        !it->second->connection->isConnected() || share_channel_id.trimmed().isEmpty()) {
        return false;
    }

    const QJsonObject obj{
        {QStringLiteral("v"), 3},
        {QStringLiteral("kind"), QStringLiteral("directSharePairingRequest")},
        {QStringLiteral("shareChannelId"), share_channel_id.trimmed()},
        {QStringLiteral("userName"), user_name.trimmed()},
        {QStringLiteral("deviceName"), device_name_},
        {QStringLiteral("full"), false},
        {QStringLiteral("pages"), QJsonArray{}},
        {QStringLiteral("deletedPages"), QJsonArray{}},
        {QStringLiteral("notebooks"), QJsonArray{}},
        {QStringLiteral("deletedNotebooks"), QJsonArray{}},
        {QStringLiteral("attachments"), QJsonArray{}},
    };
    const auto bytes = to_bytes(obj);
    const std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    return it->second->connection->send(MessageType::PagesSnapshot, payload).is_ok();
}

bool SyncManager::sendDirectShareResponse(const Uuid& device_id,
                                          const QString& share_channel_id,
                                          const QString& user_name,
                                          bool accepted,
                                          bool blocked,
                                          const QString& reason) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->connection ||
        !it->second->connection->isConnected() || share_channel_id.trimmed().isEmpty()) {
        return false;
    }

    const QJsonObject obj{
        {QStringLiteral("v"), 3},
        {QStringLiteral("kind"), QStringLiteral("directSharePairingResponse")},
        {QStringLiteral("shareChannelId"), share_channel_id.trimmed()},
        {QStringLiteral("userName"), user_name.trimmed()},
        {QStringLiteral("deviceName"), device_name_},
        {QStringLiteral("accepted"), accepted},
        {QStringLiteral("blocked"), blocked},
        {QStringLiteral("reason"), reason},
        {QStringLiteral("full"), false},
        {QStringLiteral("pages"), QJsonArray{}},
        {QStringLiteral("deletedPages"), QJsonArray{}},
        {QStringLiteral("notebooks"), QJsonArray{}},
        {QStringLiteral("deletedNotebooks"), QJsonArray{}},
        {QStringLiteral("attachments"), QJsonArray{}},
    };
    const auto bytes = to_bytes(obj);
    const std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    return it->second->connection->send(MessageType::PagesSnapshot, payload).is_ok();
}

static QHostAddress normalize_peer_address(const QHostAddress& addr) {
    bool ok = false;
    const auto v4 = addr.toIPv4Address(&ok);
    return ok ? QHostAddress(v4) : addr;
}

bool SyncManager::sendDirectSharePayload(const Uuid& device_id,
                                         const QString& share_channel_id,
                                         const std::vector<uint8_t>& payload) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->hello_received ||
        (!it->second->pairing_only && !it->second->approved) ||
        !it->second->connection || !it->second->connection->isConnected() ||
        share_channel_id.trimmed().isEmpty()) {
        return false;
    }

    const auto source = parse_object(payload, nullptr);
    if (!source) {
        return false;
    }
    auto obj = *source;
    obj[QStringLiteral("kind")] = QStringLiteral("directSharePages");
    obj[QStringLiteral("shareChannelId")] = share_channel_id.trimmed();
    const auto bytes = to_bytes(obj);
    const std::vector<uint8_t> encoded(bytes.begin(), bytes.end());
    return it->second->connection->send(MessageType::PagesSnapshot, encoded).is_ok();
}

void SyncManager::disconnectFromPeer(const Uuid& device_id) {
    auto it = peers_.find(device_id);
    if (it == peers_.end()) {
        autoconnect_attempted_.erase(device_id);
        return;
    }

    if (sync_debug_enabled()) {
        qInfo() << "SYNC: disconnectFromPeer device_id=" << QString::fromStdString(device_id.to_string());
    }

    // Important: remove from the map before calling Connection::disconnect(), because that may
    // synchronously emit signals that would otherwise re-enter and erase the same map entry.
    auto peer = std::move(it->second);
    peers_.erase(it);
    autoconnect_attempted_.erase(device_id);

    if (peer && peer->connection) {
        peer->connection->disconnect();
        auto* raw = peer->connection.release();
        if (raw) raw->deleteLater();
    }

    emit peerDisconnected(device_id);
    emit peersChanged();
}

void SyncManager::setBlockedPeerIds(const std::set<Uuid>& device_ids) {
    blocked_peer_ids_ = device_ids;

    std::vector<Uuid> blocked_connected_ids;
    blocked_connected_ids.reserve(peers_.size());
    for (const auto& [id, peer] : peers_) {
        if (peer && isBlockedPeer(id)) {
            blocked_connected_ids.push_back(id);
        }
    }
    for (const auto& id : blocked_connected_ids) {
        sendUnpair(id);
        disconnectFromPeer(id);
    }
}

void SyncManager::sendUnpair(const Uuid& device_id) {
    auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->connection || !it->second->connection->isConnected()) {
        return;
    }
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: send Unpair to" << QString::fromStdString(device_id.to_string());
    }
    it->second->connection->send(MessageType::Unpair, {});
}

void SyncManager::setTrustedPeerIds(const std::set<Uuid>& device_ids) {
    const auto generation = session_generation_;
    trusted_peer_ids_ = device_ids;

    std::vector<Uuid> stale_peer_ids;
    stale_peer_ids.reserve(peers_.size());
    for (const auto& [id, peer] : peers_) {
        if (!peer || peer->pairing_only) {
            continue;
        }
        if (!isTrustedPeer(id)) {
            stale_peer_ids.push_back(id);
        }
    }

    for (const auto& id : stale_peer_ids) {
        disconnectFromPeer(id);
        if (session_generation_ != generation) return;
    }

    for (auto it = autoconnect_attempted_.begin(); it != autoconnect_attempted_.end();) {
        if (isTrustedPeer(*it)) {
            ++it;
        } else {
            it = autoconnect_attempted_.erase(it);
        }
    }
}

void SyncManager::setPeerLegacyNames(const std::map<Uuid, QString>& names) {
    peer_legacy_names_.clear();
    for (const auto& [id, name] : names) {
        if (is_valid_legacy_workspace_name(name)) peer_legacy_names_[id] = name.trimmed();
    }
}

QString SyncManager::peerLegacyName(const Uuid& device_id) const {
    const auto it = peer_legacy_names_.find(device_id);
    return it == peer_legacy_names_.end() ? QString{} : it->second;
}

void SyncManager::observePeerLegacyName(const Uuid& device_id, const QString& legacy_name) {
    const auto name = legacy_name.trimmed();
    if (device_id.is_nil() || !is_valid_legacy_workspace_name(name)) return;
    auto& known = peer_legacy_names_[device_id];
    if (known == name) return;
    known = name;
    QMetaObject::invokeMethod(this, [this, generation = session_generation_, device_id, name]() {
        if (session_generation_ != generation) return;
        emit peerLegacyNameObserved(device_id, name);
    }, Qt::QueuedConnection);
}

int SyncManager::connectedPeerCount() const {
    if (loopback_transport_) {
        return static_cast<int>(loopback_connected_peer_ids_.size());
    }
    int count = 0;
    for (const auto& [id, peer] : peers_) {
        if (peer && peer->approved && peer->connection && peer->connection->isConnected()) {
            ++count;
        }
    }
    return count;
}

std::vector<Uuid> SyncManager::connectedPeerIds() const {
    std::vector<Uuid> ids;
    if (loopback_transport_) {
        ids.reserve(loopback_connected_peer_ids_.size());
        for (const auto& id : loopback_connected_peer_ids_) {
            if (loopback_transport_->isConnected(device_id_, id)) {
                ids.push_back(id);
            }
        }
        return ids;
    }
    for (const auto& [id, peer] : peers_) {
        if (peer && peer->approved && peer->connection && peer->connection->isConnected()) {
            ids.push_back(id);
        }
    }
    return ids;
}

bool SyncManager::isPeerConnected(const Uuid& device_id) const {
    if (loopback_transport_) {
        return loopback_connected_peer_ids_.find(device_id) != loopback_connected_peer_ids_.end()
            && loopback_transport_->isConnected(device_id_, device_id);
    }
    const auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second) {
        return false;
    }
    const auto& peer = *it->second;
    return peer.approved && peer.connection && peer.connection->isConnected();
}

QString SyncManager::peerDeviceName(const Uuid& device_id) const {
    const auto it = peers_.find(device_id);
    return it == peers_.end() || !it->second ? QString{} : it->second->device_name.trimmed();
}

QString SyncManager::peerUserName(const Uuid& device_id) const {
    const auto it = peers_.find(device_id);
    return it == peers_.end() || !it->second ? QString{} : it->second->user_name.trimmed();
}

QString SyncManager::peerHost(const Uuid& device_id) const {
    const auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second) {
        return {};
    }
    const auto& peer = *it->second;
    if (!peer.host.isNull()) {
        return peer.host.toString();
    }
    return peer.connection ? peer.connection->peerAddress().toString() : QString{};
}

uint16_t SyncManager::peerPort(const Uuid& device_id) const {
    const auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second) {
        return 0;
    }
    const auto& peer = *it->second;
    if (peer.port != 0) {
        return peer.port;
    }
    return peer.connection ? peer.connection->peerPort() : 0;
}

bool SyncManager::isPeerReadyForPairing(const Uuid& device_id) const {
    if (loopback_transport_) {
        return isPeerConnected(device_id);
    }
    const auto it = peers_.find(device_id);
    return it != peers_.end() && it->second && it->second->hello_received
        && it->second->connection && it->second->connection->isConnected();
}

uint16_t SyncManager::listeningPort() const {
    return server_ ? server_->port() : 0;
}

QHostAddress SyncManager::listeningAddress() const {
    return (server_ && server_->isListening()) ? server_->address() : QHostAddress{};
}

QString SyncManager::formatPublicKeyFingerprint(const crypto::PublicKey& key) {
    if (std::all_of(key.begin(), key.end(), [](uint8_t b) { return b == 0; })) {
        return {};
    }
    const auto fp = crypto::fingerprint(key);
    QString out;
    out.reserve(static_cast<qsizetype>(fp.size() * 2 + fp.size() / 2));
    for (size_t i = 0; i < fp.size(); ++i) {
        if (i > 0 && (i % 2) == 0) {
            out.append(QLatin1Char('-'));
        }
        out.append(QStringLiteral("%1").arg(fp[i], 2, 16, QLatin1Char('0')).toUpper());
    }
    return out;
}

QString SyncManager::localPublicKeyFingerprint() const {
    return device_id_.is_nil() ? QString{} : formatPublicKeyFingerprint(identity_.public_key);
}

QString SyncManager::peerPublicKeyFingerprint(const Uuid& device_id) const {
    const auto it = peers_.find(device_id);
    if (it == peers_.end() || !it->second || !it->second->connection) {
        return {};
    }
    if (it->second->connection->state() != Connection::State::Connected) {
        return {};
    }
    return formatPublicKeyFingerprint(it->second->connection->remotePeerKey());
}

void SyncManager::attachLoopbackTransport(LoopbackSyncTransport* transport) {
    if (loopback_transport_ == transport) {
        return;
    }
    if (loopback_transport_) {
        loopback_transport_->detach(device_id_);
    }
    loopback_transport_ = transport;
    loopback_connected_peer_ids_.clear();
    if (loopback_transport_ && !device_id_.is_nil()) {
        loopback_transport_->attach(device_id_, device_name_, this);
    }
}

void SyncManager::receiveLoopbackPeerConnected(const Uuid& device_id) {
    if (!loopback_transport_ || device_id.is_nil() || device_id == device_id_
        || !loopback_transport_->isConnected(device_id_, device_id)) {
        return;
    }
    if (loopback_connected_peer_ids_.insert(device_id).second) {
        emit peerConnected(device_id);
        emit peersChanged();
    }
}

void SyncManager::receiveLoopbackPeerDisconnected(const Uuid& device_id) {
    if (!loopback_transport_ || loopback_transport_->isConnected(device_id_, device_id)) return;
    if (loopback_connected_peer_ids_.erase(device_id)) {
        emit peerDisconnected(device_id);
        emit peersChanged();
    }
}

void SyncManager::receiveLoopbackMessage(const Uuid& peer_id,
                                         const QString& peer_device_name,
                                         MessageType type,
                                         const std::vector<uint8_t>& payload) {
    if (!loopback_transport_ || !isPeerConnected(peer_id)) {
        return;
    }

    switch (type) {
        case MessageType::PagesSnapshot: {
            QByteArray data(reinterpret_cast<const char*>(payload.data()),
                            static_cast<int>(payload.size()));
            write_sync_trace(QStringLiteral("transport_rx"), {
                {QStringLiteral("peerId"), QString::fromStdString(peer_id.to_string())},
                {QStringLiteral("messageType"), QStringLiteral("PagesSnapshot")},
                {QStringLiteral("bytes"), static_cast<int>(payload.size())},
            });
            emit pageSnapshotReceived(data, QJsonObject{}, peer_id, peer_device_name);
            break;
        }
        case MessageType::PresenceUpdate: {
            QByteArray data(reinterpret_cast<const char*>(payload.data()),
                            static_cast<int>(payload.size()));
            emit presenceReceived(peer_id, data);
            break;
        }
        default:
            break;
    }
}

void SyncManager::setupConnection(PeerConnection& peer) {
    connect(peer.connection.get(), &Connection::connected, 
            this, &SyncManager::onConnectionConnected);
    connect(peer.connection.get(), &Connection::disconnected,
            this, &SyncManager::onConnectionDisconnected);
    connect(peer.connection.get(), &Connection::stateChanged,
            this, &SyncManager::onConnectionStateChanged);
    connect(peer.connection.get(), &Connection::messageReceived,
            this, &SyncManager::onMessageReceived);
    connect(peer.connection.get(), &Connection::error,
            this, &SyncManager::error);
}

void SyncManager::onPeerDiscovered(const PeerInfo& peer) {
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: peerDiscovered device_id=" << QString::fromStdString(peer.device_id.to_string())
                << "workspace_name=" << peer.workspace_name
                << "host=" << peer.host.toString()
                << "port=" << peer.port
                << "protocol=" << peer.protocol_version;
    }
    if (peer.device_id == device_id_) {
        return;
    }
    // Auto-connect to paired devices whatever legacy workspace name they advertise; remember
    // that name so the Hello sent to a legacy device carries it.
    if (isTrustedPeer(peer.device_id) && !isBlockedPeer(peer.device_id)) {
        observePeerLegacyName(peer.device_id, peer.workspace_name);
        if (autoconnect_attempted_.insert(peer.device_id).second) {
            connectToPeer(peer.device_id);
        }
    }
    emit peerDiscovered(peer);
}

void SyncManager::onPeerLost(const Uuid& device_id) {
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: peerLost device_id=" << QString::fromStdString(device_id.to_string());
    }
    const auto it = peers_.find(device_id);
    if (it != peers_.end() && it->second && it->second->connection) {
        const auto state = it->second->connection->state();
        if (state == Connection::State::Connecting ||
            state == Connection::State::Handshaking ||
            state == Connection::State::Connected) {
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: peerLost ignored for active connection"
                        << "device_id=" << QString::fromStdString(device_id.to_string())
                        << "state=" << static_cast<int>(state);
            }
            autoconnect_attempted_.erase(device_id);
            return;
        }
    }
    disconnectFromPeer(device_id);
}

void SyncManager::onNewConnection(QTcpSocket* socket) {
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: incoming connection from"
                << (socket ? socket->peerAddress().toString() : QStringLiteral("<null>"))
                << (socket ? socket->peerPort() : 0);
    }
    // Accept incoming connection
    auto peer = std::make_unique<PeerConnection>();
    peer->device_id = Uuid::generate();  // Will be updated after handshake
    peer->connection = std::make_unique<Connection>(this);
    peer->sync_state = SyncState::Connecting;
    peer->initiated_by_us = false;
    peer->approved = false;
    peer->allow_rekey_on_hello = true;
    
    setupConnection(*peer);
    peer->connection->acceptConnection(socket, identity_);
    
    Uuid temp_id = peer->device_id;
    peers_[temp_id] = std::move(peer);
}

void SyncManager::onConnectionConnected() {
    auto* conn = qobject_cast<Connection*>(sender());
    if (!conn) return;
    
    // Find the peer
    for (auto& [id, peer] : peers_) {
        if (peer->connection.get() == conn) {
            peer->sync_state = SyncState::Streaming;
            const QString peerId = QString::fromStdString(id.to_string());
            const QString peerName = debug_peer_name(peer.get());
            // Dialing a known device: send now, echoing its last seen legacy name. Pairing-only
            // connections send now too (any name is accepted for pairing). Otherwise the peer is
            // unknown until its Hello arrives, so wait for it and reply to it (handleHello).
            const bool sendNow = peer->initiated_by_us &&
                                 (!peer->allow_rekey_on_hello || peer->pairing_only);
            if (sendNow) {
                // A failed write can disconnect synchronously and erase this peer from peers_,
                // so neither `peer` nor `id` may be used after sendHello. `conn` is deleted later.
                sendHello(*conn, hello_workspace_for_peer(workspace_name_, peerLegacyName(id), {},
                                                          isTrustedPeer(id), false,
                                                          HelloWorkspaceReason::OutboundToKnownPeer));
            } else {
                QTimer::singleShot(hello_wait_ms_, conn, [this, conn, generation = session_generation_]() {
                    if (session_generation_ != generation || !conn->isConnected()) return;
                    const auto it = std::find_if(peers_.cbegin(), peers_.cend(), [conn](const auto& entry) {
                        return entry.second && entry.second->connection.get() == conn;
                    });
                    if (it == peers_.cend() || it->second->hello_sent) return;
                    sendHello(*conn, hello_workspace_for_peer(workspace_name_, {}, {}, false, false,
                                                              HelloWorkspaceReason::WaitTimedOut));
                });
            }
            qInfo() << "SYNC: connection established"
                    << "peer_id=" << peerId
                    << "peer_name=" << peerName
                    << "endpoint=" << conn->peerAddress().toString()
                    << "port=" << conn->peerPort();
            break;
        }
    }
}

void SyncManager::onConnectionDisconnected() {
    auto* conn = qobject_cast<Connection*>(sender());
    if (!conn) return;
    if (stopping_) return;
    
    // Find and remove the peer.
    // Important: do not delete `conn` synchronously while handling its signal.
    for (auto it = peers_.begin(); it != peers_.end(); ++it) {
        if (it->second->connection.get() == conn) {
            Uuid id = it->first;
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: disconnected peer_id=" << QString::fromStdString(id.to_string());
            }
            if (it->second->connection) {
                auto* raw = it->second->connection.release();
                if (raw) raw->deleteLater();
            }
            peers_.erase(it);
            autoconnect_attempted_.erase(id);
            emit peerDisconnected(id);
            emit peersChanged();
            break;
        }
    }
}

void SyncManager::onConnectionStateChanged(Connection::State state) {
    if (sync_debug_enabled()) {
        auto* conn = qobject_cast<Connection*>(sender());
        qInfo() << "SYNC: connection stateChanged"
                << "state=" << static_cast<int>(state)
                << "endpoint=" << (conn ? conn->peerAddress().toString() : QStringLiteral("<null>"))
                << "port=" << (conn ? conn->peerPort() : 0);
    }
    if (state != Connection::State::Failed) {
        return;
    }

    auto* conn = qobject_cast<Connection*>(sender());
    if (!conn) return;
    if (stopping_) return;

    // Remove failed connections so that future presence updates can trigger retries.
    // Important: do not delete `conn` synchronously while handling its signal.
    for (auto it = peers_.begin(); it != peers_.end(); ++it) {
        if (it->second->connection.get() == conn) {
            const auto id = it->first;
            const auto endpoint = conn->peerAddress().toString();
            const auto port = conn->peerPort();
            // Unreachable paired peers are retried every few seconds; that is routine, not a fault.
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: connection failed"
                        << "peer_id=" << QString::fromStdString(id.to_string())
                        << "endpoint=" << endpoint
                        << "port=" << port;
            }
            emit error(tr("Failed to connect to %1:%2")
                           .arg(endpoint)
                           .arg(port));
            if (it->second->connection) {
                auto* raw = it->second->connection.release();
                if (raw) raw->deleteLater();
            }
            peers_.erase(it);
            autoconnect_attempted_.erase(id);
            emit peerDisconnected(id);
            emit peersChanged();
            break;
        }
    }
}

void SyncManager::onMessageReceived(MessageType type, 
                                    const std::vector<uint8_t>& payload) {
    auto* conn = qobject_cast<Connection*>(sender());
    if (!conn) return;
    
    // Find the peer
    Uuid peer_id;
    PeerConnection* peer_ptr = nullptr;
    for (const auto& [id, peer] : peers_) {
        if (peer->connection.get() == conn) {
            peer_id = id;
            peer_ptr = peer.get();
            break;
        }
    }

    if (peer_ptr && !peer_ptr->approved &&
        type != MessageType::Hello &&
        type != MessageType::PairingComplete &&
        type != MessageType::PairingReject &&
        type != MessageType::Unpair &&
        type != MessageType::PagesSnapshot) {
        // Ignore all non-Hello traffic until the user confirms the pairing.
        // PagesSnapshot allowed for pairing workspace negotiation.
        return;
    }
    
    switch (type) {
        case MessageType::Hello:
            handleHello(*conn, payload);
            break;
        case MessageType::DocumentOffer:
            if (!peerSupportsDocumentOffers(peer_id) || payload.empty() || payload.size() > 1024) return;
            emit documentOfferReceived(peer_id, QByteArray(
                reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size())));
            break;
        case MessageType::DocumentChunk:
            if (!peerSupportsDocumentChunks(peer_id) || payload.empty()
                || payload.size() > MAX_DOCUMENT_CHUNK_MESSAGE_BYTES) return;
            emit documentChunkReceived(peer_id, QByteArray(
                reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size())));
            break;
        case MessageType::DocumentReceipt:
            if (!peerSupportsDocumentReceipts(peer_id) || payload.empty() || payload.size() > 1024) return;
            emit documentReceiptReceived(peer_id, QByteArray(
                reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size())));
            break;
        case MessageType::DocumentPayload:
            if (!peerSupportsDocuments(peer_id) || payload.empty()
                || payload.size() > MAX_DOCUMENT_PAYLOAD_BYTES) return;
            emit documentPayloadReceived(peer_id, QByteArray(
                reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size())));
            break;
        case MessageType::PagesSnapshot: {
            QElapsedTimer parseTimer;
            const bool profile = qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC") ||
                                qEnvironmentVariableIsSet("ZINC_PROFILE_SYNC");
            if (profile) {
                parseTimer.start();
            }

            if (sync_debug_enabled()) {
                qInfo() << "SYNC: msg PagesSnapshot bytes=" << payload.size();
            }
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: Received PagesSnapshot bytes=" << payload.size();
            }
            if (sync_debug_enabled() && peer_ptr) {
                qInfo() << "SYNC: PagesSnapshot from peer_id="
                        << QString::fromStdString(peer_id.to_string())
                        << "peer_name=" << debug_peer_name(peer_ptr);
            }
            QByteArray data(
                reinterpret_cast<const char*>(payload.data()),
                static_cast<int>(payload.size()));
            const bool needsPairingMetadata =
                !peer_ptr || !peer_ptr->approved || peer_ptr->pairing_only ||
                data.contains("\"directShare");
            const auto objOpt = needsPairingMetadata
                ? parse_object(payload, nullptr)
                : std::optional<QJsonObject>{};
            if (objOpt) {
                const auto obj = *objOpt;
                const auto kind = obj.value("kind").toString();
                const auto shareChannelId = obj.value("shareChannelId").toString().trimmed();
                const auto userName = obj.value("userName").toString().trimmed();
                const auto deviceName = obj.value("deviceName").toString();
                if (peer_ptr && kind == QStringLiteral("directSharePairingRequest") &&
                    !shareChannelId.isEmpty()) {
                    emit directShareRequestReceived(
                        peer_id, deviceName, userName, peer_ptr->host.toString(),
                        peer_ptr->port, shareChannelId);
                    break;
                }
                if (peer_ptr && kind == QStringLiteral("directSharePairingResponse") &&
                    !shareChannelId.isEmpty()) {
                    emit directShareResponseReceived(
                        peer_id, deviceName, userName,
                        obj.value("accepted").toBool(false),
                        obj.value("blocked").toBool(false),
                        obj.value("reason").toString(),
                        shareChannelId, peer_ptr->host.toString(), peer_ptr->port);
                    break;
                }
                if (peer_ptr && (peer_ptr->pairing_only || peer_ptr->approved) &&
                    kind == QStringLiteral("directSharePages") &&
                    !shareChannelId.isEmpty()) {
                    emit directSharePayloadReceived(peer_id, shareChannelId, data);
                    break;
                }
                const auto workspaceDecisionLocked = obj.value("workspaceDecisionLocked").toBool(false);
                const auto pairingRejected = obj.value("pairingRejected").toBool(false);
                const auto pairingRejectReason = obj.value("pairingRejectReason").toString();
                const auto pagesArr = obj.value("pages");
                const bool metadataOnly = !pagesArr.isArray() || pagesArr.toArray().isEmpty();
                // A legacy requester without a name asks to join; one with a name proposes a
                // workspace. Either way this is a plain pair request: nothing local changes.
                const auto workspaceProposal = obj.value("workspaceProposal").toString().trimmed();
                const bool joinRequest = obj.value("joinWorkspace").toBool(false);
                const bool pairingRequest = metadataOnly && !workspaceDecisionLocked && !pairingRejected &&
                                            (joinRequest || !workspaceProposal.isEmpty());
                if (pairingRequest && peer_ptr) {
                    peer_ptr->pairing_request_workspace = joinRequest ? QString{} : workspaceProposal;
                    if (isTrustedPeer(peer_id)) {
                        // Already paired with this device; confirm without asking again.
                        if (sync_debug_enabled()) {
                            qInfo() << "SYNC: Pairing request from a paired device; accepting"
                                    << "remote_id=" << QString::fromStdString(peer_id.to_string());
                        }
                        sendPairingResponse(peer_id, true, QString{});
                        break;
                    }
                    qInfo() << "SYNC: Pairing request received (PagesSnapshot)"
                            << "remote_id=" << QString::fromStdString(peer_id.to_string())
                            << "remote_name=" << deviceName
                            << "endpoint=" << peer_ptr->host.toString()
                            << "port=" << peer_ptr->port;
                    emit pairingRequestReceived(peer_id, deviceName, peer_ptr->host.toString(), peer_ptr->port,
                                                userName.isEmpty() ? peer_ptr->user_name : userName);
                } else if ((workspaceDecisionLocked || pairingRejected) && metadataOnly) {
                    const auto accepted = !pairingRejected;
                    const auto reason = pairingRejected ? pairingRejectReason : QString{};
                    qInfo() << "SYNC: Pairing response received (PagesSnapshot)"
                            << "remote_id=" << QString::fromStdString(peer_id.to_string())
                            << "accepted=" << accepted
                            << "reason=" << reason;
                    if (accepted && peer_ptr) {
                        peer_ptr->pairing_accepted = true;
                        // The workspace fields only tell us the responder's legacy name.
                        const auto responseName = workspaceProposal.isEmpty()
                            ? obj.value("workspaceId").toString().trimmed()
                            : workspaceProposal;
                        observePeerLegacyName(peer_id, is_valid_legacy_workspace_name(responseName)
                                                           ? responseName
                                                           : peer_ptr->remote_workspace_name);
                    }
                    emit pairingResponseReceived(peer_id, accepted, reason);
                }
            }

            if (peer_ptr && peer_ptr->pairing_only) {
                break;
            }
            if (peer_ptr && !peer_ptr->approved) {
                // Sync data waits for the user's approval. Keep the peer's manifest so it can be
                // answered once approved; the peer resends page data in reply to our manifest.
                if (objOpt && objOpt->value(QStringLiteral("manifestOnly")).toBool(false)) {
                    peer_ptr->deferred_manifest = std::make_pair(data, *objOpt);
                }
                break;
            }

            if (profile) {
                qInfo() << "[SYNC_PROFILE] SyncManager::onMessageReceived PagesSnapshot pairing_parse_ms="
                        << parseTimer.elapsed();
                if (objOpt) {
                    const auto pagesArr = objOpt->value(QStringLiteral("pages")).toArray();
                    QStringList parts;
                    for (const auto& v : pagesArr) {
                        const auto page = v.toObject();
                        parts.append(QString::number(
                            page.value(QStringLiteral("contentMarkdown")).toString().size()));
                    }
                    qInfo() << "[SYNC_PROFILE] SyncManager::onMessageReceived rx_contentBytes="
                            << parts.join(',');
                }
            }
            const QJsonObject parsed = objOpt ? *objOpt : QJsonObject();
            const QString peerName = peer_ptr ? peer_ptr->device_name : QString{};
            write_sync_trace(QStringLiteral("transport_rx"), {
                {QStringLiteral("peerId"), QString::fromStdString(peer_id.to_string())},
                {QStringLiteral("messageType"), QStringLiteral("PagesSnapshot")},
                {QStringLiteral("bytes"), static_cast<int>(payload.size())},
            });
            emit pageSnapshotReceived(data, parsed, peer_id, peerName);
            break;
        }
        case MessageType::PresenceUpdate: {
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: msg PresenceUpdate bytes=" << payload.size();
                QJsonParseError err{};
                const auto objOpt = parse_object(payload, &err);
                if (objOpt) {
                    qInfo() << "SYNC: msg PresenceUpdate decoded"
                            << "peer_id=" << QString::fromStdString(peer_id.to_string())
                            << "pageId=" << objOpt->value(QStringLiteral("pageId")).toString()
                            << "titlePreview=" << objOpt->value(QStringLiteral("titlePreview")).toString();
                } else {
                    qInfo() << "SYNC: msg PresenceUpdate decode failed:" << err.errorString();
                }
            }
            QByteArray data(
                reinterpret_cast<const char*>(payload.data()),
                static_cast<int>(payload.size()));
            emit presenceReceived(peer_id, data);
            break;
        }
        case MessageType::Ping:
            // Respond with pong
            if (auto it = peers_.find(peer_id); it != peers_.end()) {
                it->second->connection->send(MessageType::Pong, {});
            }
            break;
        case MessageType::Unpair: {
            // Only honor unpair from a peer whose identity was established via Hello.
            if (!peer_ptr || !peer_ptr->hello_received) {
                break;
            }
            qInfo() << "SYNC: peer unpaired us"
                    << "remote_id=" << QString::fromStdString(peer_id.to_string())
                    << "remote_name=" << debug_peer_name(peer_ptr);
            QMetaObject::invokeMethod(this, [this, generation = session_generation_, peer_id]() {
                if (session_generation_ != generation) return;
                emit peerUnpaired(peer_id);
            }, Qt::QueuedConnection);
            disconnectFromPeer(peer_id);
            break;
        }
        default:
            break;
    }
}

void SyncManager::sendHello(Connection& conn, const QString& legacy_workspace_name) {
    QJsonObject obj;
    obj["id"] = QString::fromStdString(device_id_.to_string());
    // Legacy clients only accept their own workspace name here; updated ones ignore it.
    obj["ws"] = legacy_workspace_name;
    obj["wsName"] = legacy_workspace_name;
    // Trust is per paired device: neither side compares workspace names when both send this.
    obj["pairedTrust"] = 1;
    obj["name"] = device_name_;
    obj["user"] = user_name_;
    obj["port"] = static_cast<int>(listeningPort());
    obj["clientVersion"] = client_version_;
    obj["dbSchemaVersion"] = db_schema_version_;
    if (document_transfer_enabled_) {
        obj["documentProtocol"] = 1;
        if (document_receipts_enabled_) {
            obj["documentReceipts"] = 1;
            if (document_chunks_enabled_) obj["documentChunks"] = 1;
            if (document_offers_enabled_) obj["documentOffers"] = 1;
            if (document_tombstones_enabled_) obj["documentTombstones"] = 1;
        }
    }
    const auto peerIt = std::find_if(
        peers_.cbegin(), peers_.cend(),
        [&conn](const auto& entry) {
            return entry.second && entry.second->connection.get() == &conn;
        });
    obj["pairingOnly"] =
        peerIt != peers_.cend() && peerIt->second && peerIt->second->pairing_only;
    if (peerIt != peers_.cend() && peerIt->second) peerIt->second->hello_sent = true;
    const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    const std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    conn.send(MessageType::Hello, payload);
}

static int connection_rank(Connection::State state) {
    switch (state) {
        case Connection::State::Connected: return 4;
        case Connection::State::Handshaking: return 3;
        case Connection::State::Connecting: return 2;
        case Connection::State::Failed: return 1;
        case Connection::State::Disconnected: return 0;
    }
    return 0;
}

void SyncManager::handleHello(Connection& conn, const std::vector<uint8_t>& payload) {
    const QByteArray bytes(reinterpret_cast<const char*>(payload.data()),
                           static_cast<int>(payload.size()));
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(bytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (sync_debug_enabled()) {
            qInfo() << "SYNC: Hello parse failed:" << err.errorString();
        }
        return;
    }

    const auto obj = doc.object();
    const auto idStr = obj.value("id").toString();
    const auto remoteWorkspaceName = obj.value("ws").toString().trimmed().isEmpty()
        ? obj.value("wsName").toString().trimmed()
        : obj.value("ws").toString().trimmed();
    const auto remotePairedTrust = obj.value("pairedTrust").toInt(0) >= 1;
    const auto name = obj.value("name").toString();
    const auto userName = obj.value("user").toString().trimmed();
    const auto port = obj.value("port").toInt();
    const auto remoteClientVersion = obj.value("clientVersion").toString().trimmed();
    const auto remoteDbSchemaVersion = obj.value("dbSchemaVersion").toInt(-1);
    const auto remotePairingOnly = obj.value("pairingOnly").toBool(false);

    const auto remoteIdParsed = Uuid::parse(idStr.toStdString());
    if (!remoteIdParsed) {
        if (sync_debug_enabled()) {
            qInfo() << "SYNC: Hello invalid id/ws id=" << idStr << "ws=" << remoteWorkspaceName;
        }
        return;
    }

    const auto remoteId = *remoteIdParsed;

    // Find current peer entry by connection pointer.
    const auto currentIt = std::find_if(peers_.begin(), peers_.end(),
                                        [&](const auto& entry) {
                                            return entry.second && entry.second->connection.get() == &conn;
                                        });
    if (currentIt == peers_.end() || !currentIt->second) {
        return;
    }

    // Hold onto the current key before any map mutation.
    const auto currentKey = currentIt->first;
    const auto allowRekey = currentIt->second->allow_rekey_on_hello;
    currentIt->second->pairing_only = currentIt->second->pairing_only || remotePairingOnly;
    const auto pairingOnly = currentIt->second->pairing_only;
    const auto helloPeerPort = port > 0 && port <= 65535 ? static_cast<uint16_t>(port) : conn.peerPort();
    const auto helloHostStr = normalize_peer_address(conn.peerAddress()).toString();
    const bool remoteTrusted = isTrustedPeer(remoteId) && !isBlockedPeer(remoteId);
    currentIt->second->remote_workspace_name = remoteWorkspaceName;
    currentIt->second->remote_paired_trust = remotePairedTrust;

    // Reply before deciding anything, so the peer learns why it is refused (schema mismatch,
    // Unpair) the same way it did when both sides sent their Hello at once. A blocked legacy
    // peer gets its name echoed too: it ignores the Unpair that follows unless it accepted
    // this Hello.
    if (!currentIt->second->hello_sent) {
        sendHello(conn, hello_workspace_for_peer(workspace_name_, peerLegacyName(remoteId), remoteWorkspaceName,
                                                 remoteTrusted || isBlockedPeer(remoteId), remotePairedTrust,
                                                 HelloWorkspaceReason::ReplyToHello));
        // A failed write can disconnect synchronously and erase the peer.
        if (std::none_of(peers_.cbegin(), peers_.cend(), [&conn](const auto& entry) {
                return entry.second && entry.second->connection.get() == &conn;
            })) {
            return;
        }
    }

    const auto decision = decide_hello(device_id_,
                                       db_schema_version_,
                                       currentKey,
                                       allowRekey,
                                       remoteId,
                                       remoteDbSchemaVersion,
                                       remoteTrusted,
                                       pairingOnly,
                                       client_version_,
                                       remoteClientVersion);
    switch (decision.kind) {
        case HelloDecisionKind::DisconnectSelf: {
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: Hello from self, disconnecting";
            }
            conn.disconnect();
            return;
        }
        case HelloDecisionKind::DisconnectIdentityMismatch: {
            qInfo() << "SYNC: Hello identity mismatch; disconnecting"
                    << "expected_id=" << QString::fromStdString(currentKey.to_string())
                    << "remote_id=" << QString::fromStdString(remoteId.to_string())
                    << "remote_name=" << name
                    << "endpoint=" << helloHostStr
                    << "port=" << helloPeerPort;
            QMetaObject::invokeMethod(this, [this, generation = session_generation_, expected = currentKey, actual = remoteId, name, hostStr = helloHostStr, peerPort = helloPeerPort]() {
                if (session_generation_ != generation) return;
                emit peerIdentityMismatch(expected, actual, name, hostStr, peerPort);
                emit error(tr("Peer identity mismatch: expected %1 but got %2 at %3:%4. Re-pair required.")
                               .arg(QString::fromStdString(expected.to_string()),
                                    QString::fromStdString(actual.to_string()),
                                    hostStr)
                               .arg(peerPort));
            }, Qt::QueuedConnection);
            conn.disconnect();
            return;
        }
        case HelloDecisionKind::DisconnectSchemaMismatch: {
            qInfo() << "SYNC: Hello database schema mismatch; disconnecting"
                    << "remote_id=" << QString::fromStdString(remoteId.to_string())
                    << "remote_schema=" << remoteDbSchemaVersion
                    << "local_schema=" << db_schema_version_
                    << "remote_name=" << name
                    << "endpoint=" << helloHostStr
                    << "port=" << helloPeerPort;
            QMetaObject::invokeMethod(this, [this, generation = session_generation_, remoteId, remoteDbSchemaVersion, localDbSchemaVersion = db_schema_version_, name, hostStr = helloHostStr, peerPort = helloPeerPort]() {
                if (session_generation_ != generation) return;
                emit peerSchemaMismatch(remoteId, remoteDbSchemaVersion, localDbSchemaVersion, name, hostStr, peerPort);
                emit error(tr("Sync blocked: database schema mismatch with %1. Local schema v%2, peer schema v%3. Update both devices before syncing.")
                               .arg(name.isEmpty() ? QString::fromStdString(remoteId.to_string()) : name)
                               .arg(localDbSchemaVersion)
                               .arg(remoteDbSchemaVersion));
            }, Qt::QueuedConnection);
            conn.disconnect();
            return;
        }
        case HelloDecisionKind::DisconnectClientVersionIncompatible: {
            qInfo() << "SYNC: Hello Zinc major version mismatch; disconnecting"
                    << "remote_id=" << QString::fromStdString(remoteId.to_string())
                    << "remote_client_version=" << remoteClientVersion
                    << "local_client_version=" << client_version_
                    << "remote_name=" << name
                    << "endpoint=" << helloHostStr
                    << "port=" << helloPeerPort;
            QMetaObject::invokeMethod(this, [this, generation = session_generation_, remoteId, remoteClientVersion, localClientVersion = client_version_, name, hostStr = helloHostStr, peerPort = helloPeerPort]() {
                if (session_generation_ != generation) return;
                emit peerClientVersionIncompatible(remoteId, remoteClientVersion, localClientVersion, name, hostStr, peerPort);
                emit error(tr("Sync blocked: %1 is running Zinc %2 while this device is running Zinc %3. Devices with different major versions cannot sync; update both devices to the same major version.")
                               .arg(name.isEmpty() ? QString::fromStdString(remoteId.to_string()) : name,
                                    remoteClientVersion,
                                    localClientVersion));
            }, Qt::QueuedConnection);
            conn.disconnect();
            return;
        }
        case HelloDecisionKind::Accept:
            break;
    }

    // Explicitly unpaired peers get no approval prompt and no sync. They are told they were
    // unpaired, so a peer that missed the original Unpair drops its pairing instead of retrying.
    if (isBlockedPeer(remoteId)) {
        qInfo() << "SYNC: Hello from unpaired (blocked) device; disconnecting"
                << "remote_id=" << QString::fromStdString(remoteId.to_string())
                << "remote_name=" << name
                << "endpoint=" << helloHostStr
                << "port=" << helloPeerPort;
        conn.send(MessageType::Unpair, {});
        conn.disconnect();
        return;
    }

    const bool remoteSchemaVersionMissing = remoteDbSchemaVersion <= 0;
    const auto versionCompatibility = client_version_compatibility(client_version_, remoteClientVersion);
    if (client_version_needs_warning(versionCompatibility) || remoteSchemaVersionMissing) {
        qInfo() << "SYNC: Hello compatibility warning; allowing"
                << "remote_id=" << QString::fromStdString(remoteId.to_string())
                << "remote_client_version=" << remoteClientVersion
                << "local_client_version=" << client_version_
                << "remote_schema=" << remoteDbSchemaVersion
                << "local_schema=" << db_schema_version_
                << "remote_name=" << name;
        QMetaObject::invokeMethod(this, [this, generation = session_generation_, remoteId, remoteClientVersion, localClientVersion = client_version_, remoteSchemaVersionMissing, name, hostStr = helloHostStr, peerPort = helloPeerPort]() {
            if (session_generation_ != generation) return;
            emit peerClientVersionMismatch(remoteId, remoteClientVersion, localClientVersion, name, hostStr, peerPort);
            const auto peerName = name.isEmpty() ? QString::fromStdString(remoteId.to_string()) : name;
            //: Shown in place of a Zinc version the device did not report
            const auto unknown = tr("unknown");
            const auto peerVersion = remoteClientVersion.isEmpty() ? unknown : remoteClientVersion;
            const auto localVersion = localClientVersion.isEmpty() ? unknown : localClientVersion;
            //: Appended to "Sync warning: ..."; keep the leading space
            const auto schemaNote = remoteSchemaVersionMissing
                ? tr(" The peer did not report database schema metadata, so Zinc could not verify schema compatibility.")
                : QString{};
            emit warning(tr("Sync warning: %1 is running Zinc %2 while this device is running Zinc %3.%4 Sync will continue, but behavior may differ.")
                           .arg(peerName, peerVersion, localVersion, schemaNote));
        }, Qt::QueuedConnection);
    }

    const auto dropPeerSafely = [this](const Uuid& id) {
        auto it = peers_.find(id);
        if (it == peers_.end()) {
            autoconnect_attempted_.erase(id);
            return;
        }

        auto peer = std::move(it->second);
        peers_.erase(it);
        autoconnect_attempted_.erase(id);

        if (peer && peer->connection) {
            peer->connection->disconnect();
            auto* raw = peer->connection.release();
            if (raw) raw->deleteLater();
        }

        emit peerDisconnected(id);
        emit peersChanged();
    };

    {
        auto& peer = *currentIt->second;
        peer.hello_received = true;
        peer.document_protocol_supported = obj.value("documentProtocol").isDouble()
            && obj.value("documentProtocol").toDouble() == 1.0;
        peer.document_receipts_supported = obj.value("documentReceipts").isDouble()
            && obj.value("documentReceipts").toDouble() == 1.0;
        peer.document_offers_supported = obj.value("documentOffers").isDouble()
            && obj.value("documentOffers").toDouble() == 1.0;
        peer.document_chunks_supported = obj.value("documentChunks").isDouble()
            && obj.value("documentChunks").toDouble() == 1.0;
        peer.document_tombstones_supported = obj.value("documentTombstones").isDouble()
            && obj.value("documentTombstones").toDouble() == 1.0;
        peer.device_name = name;
        peer.user_name = userName;
        peer.host = normalize_peer_address(conn.peerAddress());
        peer.port = port > 0 && port <= 65535 ? static_cast<uint16_t>(port) : conn.peerPort();

        if (sync_debug_enabled()) {
            qInfo() << "SYNC: Hello received"
                    << "remote_id=" << QString::fromStdString(remoteId.to_string())
                    << "remote_name=" << name
                    << "host=" << peer.host.toString()
                    << "port=" << peer.port
                    << "initiated_by_us=" << peer.initiated_by_us
                    << "current_key=" << QString::fromStdString(currentKey.to_string());
        }
    }

    if (currentKey != remoteId) {
        QMetaObject::invokeMethod(this, [this, generation = session_generation_, currentKey, remoteId]() {
            if (session_generation_ != generation) return;
            emit peerRekeyed(currentKey, remoteId);
        }, Qt::QueuedConnection);
    }

    // If we already have an entry for this remoteId, dedupe.
    auto existingIt = peers_.find(remoteId);
    if (existingIt != peers_.end() && existingIt->second && existingIt->first != currentKey) {
        auto& existingPeer = *existingIt->second;

        const auto currentPeerIt = peers_.find(currentKey);
        if (currentPeerIt == peers_.end() || !currentPeerIt->second) {
            return;
        }
        auto& currentPeer = *currentPeerIt->second;

        const auto existingRank = connection_rank(existingPeer.connection ? existingPeer.connection->state()
                                                                         : Connection::State::Disconnected);
        const auto currentRank = connection_rank(currentPeer.connection ? currentPeer.connection->state()
                                                                       : Connection::State::Disconnected);

        const auto existingInitiator = existingPeer.initiated_by_us ? device_id_ : remoteId;
        const auto currentInitiator = currentPeer.initiated_by_us ? device_id_ : remoteId;

        const auto keepExisting =
            (existingRank > currentRank) ||
            (existingRank == currentRank && existingInitiator < currentInitiator);

        if (keepExisting) {
            dropPeerSafely(currentKey);
            return;
        }

        dropPeerSafely(remoteId);
    }

    // Rekey the map entry to the real remoteId if needed (incoming connections start with a temp id).
    if (currentKey != remoteId) {
        auto node = peers_.extract(currentKey);
        node.key() = remoteId;
        peers_.insert(std::move(node));
    }

    // Re-acquire the peer after potential rekey/dedup.
    auto updatedIt = peers_.find(remoteId);
    if (updatedIt == peers_.end() || !updatedIt->second) {
        return;
    }
    auto& updatedPeer = *updatedIt->second;
    const auto hostStr = updatedPeer.host.toString();
    const auto peerPort = updatedPeer.port;
    const bool initiatedByUs = updatedPeer.initiated_by_us;

    // Use queued emission to avoid re-entrancy hazards (slots may trigger additional sync actions).
    QMetaObject::invokeMethod(this, [this, generation = session_generation_, remoteId, name, hostStr, peerPort]() {
        if (session_generation_ != generation) return;
        emit peerHelloReceived(remoteId, name, hostStr, peerPort);
    }, Qt::QueuedConnection);

    if (remoteTrusted) {
        observePeerLegacyName(remoteId, remoteWorkspaceName);
    }

    if (decision.access == HelloAccess::PairingOnly) {
        updatedPeer.approved = false;
        return;
    }

    if (decision.access == HelloAccess::NeedsApproval) {
        qInfo() << "SYNC: peer approval required (untrusted peer)"
                << "remote_id=" << QString::fromStdString(remoteId.to_string())
                << "remote_name=" << name
                << "endpoint=" << hostStr
                << "port=" << peerPort;
        updatedPeer.approved = false;
        emit peerApprovalRequired(remoteId, name, hostStr, peerPort, updatedPeer.user_name);
        return;
    }

    // For inbound connections that were not discovered locally (e.g. manual/Tailscale), require
    // an explicit confirmation from the user before treating the peer as connected.
    const bool discovered =
        discovery_ && discovery_->peer(remoteId).has_value();
    if (!initiatedByUs && !discovered) {
        qInfo() << "SYNC: peer approval required"
                << "remote_id=" << QString::fromStdString(remoteId.to_string())
                << "remote_name=" << name
                << "endpoint=" << hostStr
                << "port=" << peerPort;
        updatedPeer.approved = false;
        emit peerApprovalRequired(remoteId, name, hostStr, peerPort, updatedPeer.user_name);
        return;
    }

    updatedPeer.approved = true;
    emit_peer_connected_later(this, remoteId);
    emit peersChanged();
}

bool SyncManager::hasUsableConnection(const Uuid& device_id, bool pairing_only) {
    const auto is_open = [this](const Uuid& id) {
        const auto it = peers_.find(id);
        if (it == peers_.end() || !it->second || !it->second->connection) return false;
        const auto state = it->second->connection->state();
        return state == Connection::State::Connected ||
               state == Connection::State::Connecting ||
               state == Connection::State::Handshaking;
    };
    if (!is_open(device_id)) {
        return false;
    }
    const auto& peer = *peers_.at(device_id);
    if (pairing_only || !peer.pairing_only || !peer.pairing_accepted || !isTrustedPeer(device_id)) {
        return true;
    }
    // The pairing that opened this connection has been accepted, but a pairing-only connection
    // never carries sync data. Replace it, as a restart would.
    qInfo() << "SYNC: replacing pairing-only connection with a sync connection device_id="
            << QString::fromStdString(device_id.to_string());
    disconnectFromPeer(device_id);
    // A peerDisconnected handler may already have reconnected.
    return is_open(device_id);
}

bool SyncManager::isTrustedPeer(const Uuid& device_id) const {
    return trusted_peer_ids_.find(device_id) != trusted_peer_ids_.end();
}

bool SyncManager::isBlockedPeer(const Uuid& device_id) const {
    return blocked_peer_ids_.find(device_id) != blocked_peer_ids_.end();
}

bool SyncManager::setDocumentTransferEnabled(bool enabled) {
    if (started_) return false;
    document_transfer_enabled_ = enabled;
    return true;
}

bool SyncManager::peerSupportsDocuments(const Uuid& device_id) const {
    const auto it = peers_.find(device_id);
    return document_transfer_enabled_ && it != peers_.end() && it->second
        && it->second->hello_received && it->second->document_protocol_supported
        && it->second->approved && !it->second->pairing_only
        && it->second->connection && it->second->connection->isConnected();
}

bool SyncManager::sendDocumentPayload(const Uuid& device_id, const QByteArray& payload) {
    if (payload.isEmpty() || payload.size() > MAX_DOCUMENT_PAYLOAD_BYTES
        || !peerSupportsDocuments(device_id)) return false;
    return peers_.at(device_id)->connection->send(MessageType::DocumentPayload,
        std::vector<uint8_t>(payload.begin(), payload.end())).is_ok();
}

bool SyncManager::setDocumentOffersEnabled(bool enabled) {
    if (started_) return false;
    document_offers_enabled_ = enabled;
    return true;
}

bool SyncManager::peerSupportsDocumentOffers(const Uuid& device_id) const {
    return document_offers_enabled_ && peerSupportsDocumentReceipts(device_id)
        && peers_.at(device_id)->document_offers_supported;
}

bool SyncManager::sendDocumentOffer(const Uuid& device_id, const QByteArray& payload) {
    if (payload.isEmpty() || payload.size() > 1024 || !peerSupportsDocumentOffers(device_id)) return false;
    return peers_.at(device_id)->connection->send(MessageType::DocumentOffer,
        std::vector<uint8_t>(payload.begin(), payload.end())).is_ok();
}

bool SyncManager::setDocumentTombstonesEnabled(bool enabled) {
    if (started_) return false;
    document_tombstones_enabled_ = enabled;
    return true;
}

bool SyncManager::peerSupportsDocumentTombstones(const Uuid& device_id) const {
    return document_tombstones_enabled_ && peerSupportsDocumentReceipts(device_id)
        && peers_.at(device_id)->document_tombstones_supported;
}

bool SyncManager::setDocumentChunksEnabled(bool enabled) {
    if (started_) return false;
    document_chunks_enabled_ = enabled;
    return true;
}

bool SyncManager::peerSupportsDocumentChunks(const Uuid& device_id) const {
    return document_chunks_enabled_ && peerSupportsDocumentReceipts(device_id)
        && peers_.at(device_id)->document_chunks_supported;
}

bool SyncManager::sendDocumentChunk(const Uuid& device_id, const QByteArray& payload) {
    if (payload.isEmpty() || payload.size() > MAX_DOCUMENT_CHUNK_MESSAGE_BYTES
        || !peerSupportsDocumentChunks(device_id)) return false;
    return peers_.at(device_id)->connection->send(MessageType::DocumentChunk,
        std::vector<uint8_t>(payload.begin(), payload.end())).is_ok();
}

bool SyncManager::setDocumentReceiptsEnabled(bool enabled) {
    if (started_) return false;
    document_receipts_enabled_ = enabled;
    return true;
}

bool SyncManager::peerSupportsDocumentReceipts(const Uuid& device_id) const {
    return document_receipts_enabled_ && peerSupportsDocuments(device_id)
        && peers_.at(device_id)->document_receipts_supported;
}

Connection* SyncManager::documentConnection(const Uuid& device_id) const {
    return peerSupportsDocuments(device_id) ? peers_.at(device_id)->connection.get() : nullptr;
}

bool SyncManager::sendDocumentReceipt(const Uuid& device_id, const QByteArray& payload) {
    if (payload.isEmpty() || payload.size() > 1024 || !peerSupportsDocumentReceipts(device_id)) return false;
    return peers_.at(device_id)->connection->send(MessageType::DocumentReceipt,
        std::vector<uint8_t>(payload.begin(), payload.end())).is_ok();
}

std::vector<Uuid> SyncManager::documentPeerIds() const {
    std::vector<Uuid> ids;
    for (const auto& [id, peer] : peers_) {
        if (peerSupportsDocuments(id)) ids.push_back(id);
    }
    return ids;
}

void SyncManager::sendPageSnapshot(const std::vector<uint8_t>& payload) {
    write_sync_trace(QStringLiteral("transport_send"), {
        {QStringLiteral("messageType"), QStringLiteral("PagesSnapshot")},
        {QStringLiteral("bytes"), static_cast<int>(payload.size())},
        {QStringLiteral("peerCount"), connectedPeerCount()},
    });
    if (loopback_transport_) {
        loopback_transport_->send(device_id_, MessageType::PagesSnapshot, payload);
        return;
    }
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: Sending PagesSnapshot bytes=" << payload.size()
                 << "peers=" << peers_.size()
                 << "connectedPeers=" << connectedPeerCount();
    }
    std::vector<QPointer<Connection>> targets;
    targets.reserve(peers_.size());
    for (const auto& [id, peer] : peers_) {
        if (peer && !peer->pairing_only &&
            peer->connection && peer->connection->isConnected()) {
            targets.push_back(peer->connection.get());
        }
    }
    if (sync_debug_enabled() && targets.empty()) {
        qInfo() << "SYNC: sendPageSnapshot no connected peers; skipping send";
    }
    if (sync_debug_enabled()) {
        for (const auto& [id, peer] : peers_) {
            if (!peer || !peer->connection || !peer->connection->isConnected()) continue;
            qInfo() << "SYNC: sendPageSnapshot target_id=" << QString::fromStdString(id.to_string())
                    << "target_name=" << debug_peer_name(peer.get());
        }
    }
    for (const auto& conn : targets) {
        if (conn && conn->isConnected()) {
            conn->send(MessageType::PagesSnapshot, payload);
        }
    }
}

void SyncManager::sendPresenceUpdate(const std::vector<uint8_t>& payload) {
    if (loopback_transport_) {
        loopback_transport_->send(device_id_, MessageType::PresenceUpdate, payload);
        return;
    }
    if (sync_debug_enabled()) {
        QString preview;
        QString pageId;
        QJsonParseError err{};
        const auto objOpt = parse_object(payload, &err);
        if (objOpt) {
            pageId = objOpt->value(QStringLiteral("pageId")).toString();
            preview = objOpt->value(QStringLiteral("titlePreview")).toString();
        }
        qInfo() << "SYNC: sendPresenceUpdate bytes=" << payload.size()
                << "pageId=" << pageId
                << "titlePreview=" << preview
                << "connectedPeers=" << connectedPeerCount();
    }
    std::vector<QPointer<Connection>> targets;
    targets.reserve(peers_.size());
    std::vector<QString> targetIds;
    targetIds.reserve(peers_.size());
    for (const auto& [id, peer] : peers_) {
        if (peer && !peer->pairing_only &&
            peer->connection && peer->connection->isConnected()) {
            targets.push_back(peer->connection.get());
            if (sync_debug_enabled()) {
                targetIds.push_back(QString::fromStdString(id.to_string()));
            }
        }
    }
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: sendPresenceUpdate targets=" << targetIds;
    }
    for (const auto& conn : targets) {
        if (conn && conn->isConnected()) {
            conn->send(MessageType::PresenceUpdate, payload);
        }
    }
}

} // namespace zinc::network
