#include "ui/controllers/SyncController.hpp"
#include "ui/DataStore.hpp"
#include "core/types.hpp"
#include "crypto/keys.hpp"
#include "ui/controllers/SyncInboundCoordinator.hpp"
#include "ui/controllers/SyncOutboundCoordinator.hpp"
#include "ui/controllers/sync_presence.hpp"
#include "network/sync_trace.hpp"
#include <array>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSettings>
#include <QDateTime>
#include <algorithm>
#include <vector>

namespace zinc::ui {

struct ParsedPageSnapshot {
    bool valid = false;
    bool manifest_only = false;
    QString raw_payload;
    QString remote_device_id;
    QString remote_device_name;
    QVariantList pages;
    QVariantList blocks;
    QVariantList deleted_pages;
    QVariantList attachments;
    QVariantList notebooks;
    QVariantList deleted_notebooks;
    QVariantMap manifest;
};

namespace {

constexpr const char* kSettingsDeviceId = "sync/device_id";
constexpr const char* kSettingsWorkspaceName = "sync/workspace_name";
constexpr const char* kSettingsDeviceName = "sync/device_name";
constexpr qsizetype kPatchPreviewMaxChars = 512;
constexpr int kDiscoveredPeerFailureThreshold = 3;

void persist_setting(QSettings& settings, const char* key, const QVariant& value) {
    settings.setValue(QString::fromLatin1(key), value);
    settings.sync();
}

Uuid get_or_create_device_id(QSettings& settings) {
    const QString device_id_key = QString::fromLatin1(kSettingsDeviceId);
    QString stored_id = settings.value(device_id_key).toString();
    if (!stored_id.isEmpty()) {
        auto parsed_id = Uuid::parse(stored_id.toStdString());
        if (parsed_id) {
            return *parsed_id;
        }
    }
    auto id = Uuid::generate();
    settings.setValue(device_id_key, QString::fromStdString(id.to_string()));
    return id;
}

const SyncPresence* newest_presence(const std::map<Uuid, SyncPresence>& presences) {
    if (presences.empty()) return nullptr;
    const auto it = std::max_element(
        presences.begin(),
        presences.end(),
        [](const auto& a, const auto& b) {
            return a.second.updated_at_ms < b.second.updated_at_ms;
        });
    return it != presences.end() ? &it->second : nullptr;
}

std::set<Uuid> trusted_peer_ids_from_store(DataStore* store) {
    std::set<Uuid> trusted_peer_ids;
    if (!store) {
        return trusted_peer_ids;
    }

    const auto paired_devices = store->getPairedDevices();
    for (const auto& entry : paired_devices) {
        const auto device = entry.toMap();
        const auto device_id = device.value(QStringLiteral("deviceId")).toString();
        const auto parsed = Uuid::parse(device_id.toStdString());
        if (parsed) {
            trusted_peer_ids.insert(*parsed);
        }
    }
    return trusted_peer_ids;
}

std::set<Uuid> blocked_peer_ids_from_store(DataStore* store) {
    std::set<Uuid> blocked_peer_ids;
    if (!store) {
        return blocked_peer_ids;
    }

    const auto unpaired_devices = store->getUnpairedDevices();
    for (const auto& entry : unpaired_devices) {
        const auto device = entry.toMap();
        const auto device_id = device.value(QStringLiteral("deviceId")).toString();
        const auto parsed = Uuid::parse(device_id.toStdString());
        if (parsed) {
            blocked_peer_ids.insert(*parsed);
        }
    }
    return blocked_peer_ids;
}

bool sync_profile_enabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC") ||
           qEnvironmentVariableIsSet("ZINC_PROFILE_SYNC");
}

bool sync_snapshot_log_enabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC");
}

QString escaped_log_preview(QString value, qsizetype maxChars) {
    value.replace(QStringLiteral("\\"), QStringLiteral("\\\\"));
    value.replace(QStringLiteral("\r"), QStringLiteral("\\r"));
    value.replace(QStringLiteral("\n"), QStringLiteral("\\n"));
    value.replace(QStringLiteral("\t"), QStringLiteral("\\t"));
    if (value.size() <= maxChars) {
        return value;
    }
    return value.left(maxChars) + QStringLiteral("...<truncated>");
}

struct PageSnapshotShape {
    int pages = 0;
    int full_content_pages = 0;
    int patch_pages = 0;
    qsizetype content_bytes = 0;
    qsizetype patch_bytes = 0;
};

PageSnapshotShape page_snapshot_shape(const QJsonObject& obj) {
    PageSnapshotShape shape;
    const auto pages = obj.value(QStringLiteral("pages")).toArray();
    shape.pages = pages.size();
    for (const auto& value : pages) {
        const auto page = value.toObject();
        if (page.contains(QStringLiteral("contentMarkdown"))) {
            shape.full_content_pages += 1;
            shape.content_bytes += page.value(QStringLiteral("contentMarkdown")).toString().toUtf8().size();
        }
        if (page.contains(QStringLiteral("contentPatch"))) {
            shape.patch_pages += 1;
            shape.patch_bytes += page.value(QStringLiteral("contentPatch")).toString().toUtf8().size();
        }
    }
    return shape;
}

void log_page_snapshot_deltas(const char* label, const QJsonObject& obj) {
    const auto pages = obj.value(QStringLiteral("pages")).toArray();
    for (const auto& value : pages) {
        const auto page = value.toObject();
        const auto content = page.value(QStringLiteral("contentMarkdown")).toString();
        const auto patch = page.value(QStringLiteral("contentPatch")).toString();
        qInfo() << "[SYNC_PROFILE]" << label
                << "pageId=" << page.value(QStringLiteral("pageId")).toString()
                << "updatedAt=" << page.value(QStringLiteral("updatedAt")).toString()
                << "baseUpdatedAt=" << page.value(QStringLiteral("baseUpdatedAt")).toString()
                << "hasFullContent=" << page.contains(QStringLiteral("contentMarkdown"))
                << "hasPatch=" << page.contains(QStringLiteral("contentPatch"))
                << "contentBytes=" << content.toUtf8().size()
                << "patchBytes=" << patch.toUtf8().size();
        if (sync_snapshot_log_enabled() && page.contains(QStringLiteral("contentPatch"))) {
            qInfo() << "[SYNC_DEBUG]" << label
                    << "pageId=" << page.value(QStringLiteral("pageId")).toString()
                    << "contentPatchPreview=" << escaped_log_preview(patch, kPatchPreviewMaxChars);
        }
    }
}

ParsedPageSnapshot parse_page_snapshot_from_object(const QJsonObject& obj, const QString& rawPayload) {
    ParsedPageSnapshot result;
    result.raw_payload = rawPayload;
    if (obj.value(QStringLiteral("manifestOnly")).toBool(false)) {
        result.valid = true;
        result.manifest_only = true;
        result.manifest.insert(
            QStringLiteral("pageManifest"),
            obj.value(QStringLiteral("pageManifest")).toArray().toVariantList());
        result.manifest.insert(
            QStringLiteral("attachmentManifest"),
            obj.value(QStringLiteral("attachmentManifest")).toArray().toVariantList());
        return result;
    }
    const auto pagesValue = obj.value(QStringLiteral("pages"));
    if (!pagesValue.isArray()) {
        return result;
    }
    result.valid = true;
    result.pages = pagesValue.toArray().toVariantList();

    const auto attachmentsValue = obj.value(QStringLiteral("attachments"));
    if (attachmentsValue.isArray()) {
        result.attachments = attachmentsValue.toArray().toVariantList();
    }
    const auto blocksValue = obj.value(QStringLiteral("blocks"));
    if (blocksValue.isArray()) {
        result.blocks = blocksValue.toArray().toVariantList();
    }
    const auto deletedPagesValue = obj.value(QStringLiteral("deletedPages"));
    if (deletedPagesValue.isArray()) {
        result.deleted_pages = deletedPagesValue.toArray().toVariantList();
    }
    const auto notebooksValue = obj.value(QStringLiteral("notebooks"));
    if (notebooksValue.isArray()) {
        result.notebooks = notebooksValue.toArray().toVariantList();
    }
    const auto deletedNotebooksValue = obj.value(QStringLiteral("deletedNotebooks"));
    if (deletedNotebooksValue.isArray()) {
        result.deleted_notebooks = deletedNotebooksValue.toArray().toVariantList();
    }
    return result;
}

ParsedPageSnapshot parse_page_snapshot_payload(const QByteArray& payload) {
    QElapsedTimer parseTimer;
    if (sync_profile_enabled()) {
        parseTimer.start();
    }

    ParsedPageSnapshot result;
    result.raw_payload = QString::fromUtf8(payload);
    const auto doc = QJsonDocument::fromJson(payload);
    if (doc.isNull() || !doc.isObject()) {
        return result;
    }

    const auto obj = doc.object();
    if (obj.value(QStringLiteral("manifestOnly")).toBool(false)) {
        result.valid = true;
        result.manifest_only = true;
        result.manifest.insert(
            QStringLiteral("pageManifest"),
            obj.value(QStringLiteral("pageManifest")).toArray().toVariantList());
        result.manifest.insert(
            QStringLiteral("attachmentManifest"),
            obj.value(QStringLiteral("attachmentManifest")).toArray().toVariantList());
        return result;
    }
    const auto pagesValue = obj.value(QStringLiteral("pages"));
    if (!pagesValue.isArray()) {
        return result;
    }

    result.valid = true;
    result.pages = pagesValue.toArray().toVariantList();

    const auto attachmentsValue = obj.value(QStringLiteral("attachments"));
    if (attachmentsValue.isArray()) {
        result.attachments = attachmentsValue.toArray().toVariantList();
    }

    const auto blocksValue = obj.value(QStringLiteral("blocks"));
    if (blocksValue.isArray()) {
        result.blocks = blocksValue.toArray().toVariantList();
    }

    const auto deletedPagesValue = obj.value(QStringLiteral("deletedPages"));
    if (deletedPagesValue.isArray()) {
        result.deleted_pages = deletedPagesValue.toArray().toVariantList();
    }

    const auto notebooksValue = obj.value(QStringLiteral("notebooks"));
    if (notebooksValue.isArray()) {
        result.notebooks = notebooksValue.toArray().toVariantList();
    }

    const auto deletedNotebooksValue = obj.value(QStringLiteral("deletedNotebooks"));
    if (deletedNotebooksValue.isArray()) {
        result.deleted_notebooks = deletedNotebooksValue.toArray().toVariantList();
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] SyncController::parse_page_snapshot_payload bytes=" << payload.size()
                << "pages=" << result.pages.size()
                << "elapsed_ms=" << parseTimer.elapsed();
    }

    return result;
}

} // namespace

SyncController::SyncController(QObject* parent)
    : QObject(parent)
    , sync_manager_(std::make_unique<network::SyncManager>(this))
{
    snapshot_parse_pool_.setMaxThreadCount(1);
    snapshot_parse_pool_.setExpiryTimeout(-1);
    sync_activity_hold_timer_.setSingleShot(true);
    sync_activity_hold_timer_.setInterval(400);
    connect(&sync_activity_hold_timer_, &QTimer::timeout, this, [this]() {
        sync_activity_hold_ = false;
        notifySyncActivityIfChanged();
    });

    auto* data_store = DataStore::create(nullptr, nullptr);
    sync_manager_->setCompatibilityInfo(QString{}, DataStore::kCurrentSchemaVersion);
    const auto refresh_trusted_peers = [this, data_store]() {
        sync_manager_->setTrustedPeerIds(trusted_peer_ids_from_store(data_store));
    };
    refresh_trusted_peers();
    const auto refresh_blocked_peers = [this, data_store]() {
        sync_manager_->setBlockedPeerIds(blocked_peer_ids_from_store(data_store));
    };
    refresh_blocked_peers();
    if (data_store) {
        connect(data_store, &DataStore::pairedDevicesChanged,
                this, refresh_trusted_peers);
        connect(data_store, &DataStore::unpairedDevicesChanged,
                this, refresh_blocked_peers);
        connect(data_store, &DataStore::currentUserNameChanged,
                this, [this]() {
                    if (!configured_ || workspace_name_.isEmpty()) {
                        return;
                    }
                    const auto wasSyncing = sync_manager_->isSyncing();
                    if (wasSyncing) {
                        stopSync();
                    }
                    configureInternal(workspace_name_, device_name_, false, true);
                    if (wasSyncing) {
                        startSync();
                    }
                });
        connect(sync_manager_.get(), &network::SyncManager::peerUnpaired,
                this, [data_store](const Uuid& device_id) {
                    // The peer unpaired us: drop our side of the pairing so we stop
                    // reconnecting, but do not block it (re-pairing stays possible).
                    data_store->removePairedDevice(QString::fromStdString(device_id.to_string()));
                });
    }

    const auto upsertDiscoveredPeer =
        [this](const QString& deviceId,
               const QString& deviceName,
               const QString& userName,
               const QString& workspaceName,
               const QString& host,
               int port) {
            if (deviceId.isEmpty()) return;
            clearDiscoveredPeerFailures(deviceId);

            QVariantMap device;
            device["deviceId"] = deviceId;
            device["deviceName"] = deviceName;
            device["userName"] = userName;
            device["workspaceName"] = workspaceName;
            device["workspaceId"] = workspaceName;
            device["host"] = host;
            device["port"] = port;
            device["lastSeen"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

            bool updated = false;
            for (auto i = 0; i < discovered_peers_.size(); ++i) {
                const auto existing = discovered_peers_[i].toMap();
                if (existing.value("deviceId").toString() == deviceId) {
                    if (device.value("userName").toString().isEmpty()) {
                        device["userName"] = existing.value("userName");
                    }
                    discovered_peers_[i] = device;
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                discovered_peers_.append(device);
            }
            emit discoveredPeersChanged();
        };

    connect(sync_manager_.get(), &network::SyncManager::syncingChanged,
            this, [this]() {
                if (outbound_coordinator_) {
                    outbound_coordinator_->setSyncing(sync_manager_->isSyncing());
                }
                emit syncingChanged();
            });
    connect(sync_manager_.get(), &network::SyncManager::peersChanged,
            this, [this]() {
                if (outbound_coordinator_) {
                    outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
                }
                emit peerCountChanged();
                emit peersChanged();
            });
    connect(sync_manager_.get(), &network::SyncManager::peerConnected,
            this, [this](const Uuid& device_id) {
                clearDiscoveredPeerFailures(QString::fromStdString(device_id.to_string()));
                if (outbound_coordinator_) {
                    outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
                    outbound_coordinator_->handlePeerConnected(QString::fromStdString(device_id.to_string()));
                }
                emit peerConnected(QString::fromStdString(device_id.to_string()));
                emit peerCountChanged();
                emit peersChanged();
            });
    connect(sync_manager_.get(), &network::SyncManager::peerDisconnected,
            this, [this](const Uuid& device_id) {
                recordDiscoveredPeerFailure(QString::fromStdString(device_id.to_string()));
                if (outbound_coordinator_) {
                    outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
                }
                emit peerDisconnected(QString::fromStdString(device_id.to_string()));
                emit peerCountChanged();
                emit peersChanged();
                if (remote_presences_.erase(device_id) > 0) {
                    if (outbound_coordinator_) {
                        outbound_coordinator_->setRemoteAutoSyncEnabled(remoteAutoSyncEnabled());
                    }
                    emit remotePresenceChanged();
                }
            });
    connect(sync_manager_.get(), &network::SyncManager::peerDiscovered,
            this, [this, upsertDiscoveredPeer](const network::PeerInfo& peer) {
                emit peerDiscovered(
                    QString::fromStdString(peer.device_id.to_string()),
                    peer.device_name,
                    peer.workspace_name,
                    peer.host.toString(),
                    static_cast<int>(peer.port));

                upsertDiscoveredPeer(
                    QString::fromStdString(peer.device_id.to_string()),
                    peer.device_name,
                    peer.user_name,
                    peer.workspace_name,
                    peer.host.toString(),
                    static_cast<int>(peer.port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerHelloReceived,
            this, [this, upsertDiscoveredPeer](const Uuid& device_id,
                         const QString& device_name,
                         const QString& workspace_name,
                         const QString& host,
                         uint16_t port) {
                upsertDiscoveredPeer(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    QString{},
                    workspace_name_,
                    host,
                    static_cast<int>(port));
                sendPendingDirectShareRequest(device_id);
                sendPendingDirectShareResponse(device_id);
                sendPendingDevicePairingRequest(device_id);
                emit peerHelloReceived(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    workspace_name,
                    host,
                    static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerIdentityMismatch,
            this, [this](const Uuid& expected_device_id,
                         const Uuid& actual_device_id,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                emit peerIdentityMismatch(
                    QString::fromStdString(expected_device_id.to_string()),
                    QString::fromStdString(actual_device_id.to_string()),
                    device_name,
                    host,
                    static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerWorkspaceMismatch,
            this, [this](const Uuid& device_id,
                         const QString& remote_workspace_name,
                         const QString& local_workspace_name,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                emit peerWorkspaceMismatch(
                    QString::fromStdString(device_id.to_string()),
                    remote_workspace_name,
                    local_workspace_name,
                    device_name,
                    host,
                    static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerSchemaMismatch,
            this, [this](const Uuid& device_id,
                         int remote_db_schema_version,
                         int local_db_schema_version,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                emit peerSchemaMismatch(
                    QString::fromStdString(device_id.to_string()),
                    remote_db_schema_version,
                    local_db_schema_version,
                    device_name,
                    host,
                    static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerClientVersionMismatch,
            this, [this](const Uuid& device_id,
                         const QString& remote_client_version,
                         const QString& local_client_version,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                emit peerClientVersionMismatch(
                    QString::fromStdString(device_id.to_string()),
                    remote_client_version,
                    local_client_version,
                    device_name,
                    host,
                    static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerApprovalRequired,
            this, [this, upsertDiscoveredPeer](const Uuid& device_id,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                upsertDiscoveredPeer(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    QString{},
                    workspace_name_,
                    host,
                    static_cast<int>(port));
                emit peerApprovalRequired(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    host,
                    static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::pairingRequestReceived,
            this, [this](const Uuid& device_id,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port,
                         const QString& workspace_name) {
                emit pairingRequestReceived(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    host,
                    static_cast<int>(port),
                    workspace_name);
            });
    connect(sync_manager_.get(), &network::SyncManager::pairingResponseReceived,
            this, [this](const Uuid& device_id,
                         bool accepted,
                         const QString& reason,
                         const QString& workspace_name) {
                if (pending_device_pairing_request_ &&
                    pending_device_pairing_request_->device_id == device_id) {
                    pending_device_pairing_request_.reset();
                }
                emit pairingResponseReceived(
                    QString::fromStdString(device_id.to_string()),
                    accepted,
                    reason,
                    workspace_name);
            });
    connect(sync_manager_.get(), &network::SyncManager::directShareRequestReceived,
            this, [this](const Uuid& device_id,
                         const QString& device_name,
                         const QString& user_name,
                         const QString& host,
                         uint16_t port,
                         const QString& share_channel_id) {
                pending_direct_share_response_ = PendingDirectShareResponse{
                    device_id,
                    host,
                    port,
                    share_channel_id,
                };
                emit directShareRequestReceived(
                    QString::fromStdString(device_id.to_string()),
                    device_name, user_name, host, static_cast<int>(port),
                    share_channel_id);
            });
    connect(sync_manager_.get(), &network::SyncManager::directShareResponseReceived,
            this, [this](const Uuid& device_id,
                         const QString& device_name,
                         const QString& user_name,
                         bool accepted,
                         bool blocked,
                         const QString& reason,
                         const QString& share_channel_id,
                         const QString& host,
                         uint16_t port) {
                if (pending_direct_share_request_ &&
                    pending_direct_share_request_->device_id == device_id &&
                    pending_direct_share_request_->channel_id == share_channel_id) {
                    pending_direct_share_request_.reset();
                }
                emit directShareResponseReceived(
                    QString::fromStdString(device_id.to_string()),
                    device_name, user_name, accepted, blocked, reason,
                    share_channel_id, host, static_cast<int>(port));
            });
    connect(sync_manager_.get(), &network::SyncManager::directSharePayloadReceived,
            this, [this](const Uuid& device_id,
                         const QString& share_channel_id,
                         const QByteArray& payload) {
                emit directSharePayloadReceived(
                    QString::fromStdString(device_id.to_string()),
                    share_channel_id,
                    QString::fromUtf8(payload));
            });
    connect(sync_manager_.get(), &network::SyncManager::pageSnapshotReceived,
            this, qOverload<const QByteArray&, const QJsonObject&, const Uuid&, const QString&>(
                &SyncController::handleIncomingPageSnapshot));
    connect(sync_manager_.get(), &network::SyncManager::presenceReceived,
            this, [this](const Uuid& peer_id, const QByteArray& payload) {
                const auto parsed = parseSyncPresence(payload);
                if (!parsed) {
                    return;
                }
                if (qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC")) {
                    qInfo() << "SYNC: presenceReceived peer=" << QString::fromStdString(peer_id.to_string())
                            << "autoSyncEnabled=" << parsed->auto_sync_enabled
                            << "pageId=" << parsed->page_id
                            << "blockIndex=" << parsed->block_index
                            << "cursorPos=" << parsed->cursor_pos
                            << "titlePreview=" << parsed->title_preview;
                }
                const auto it = remote_presences_.find(peer_id);
                const auto changed =
                    (it == remote_presences_.end()) ||
                    (it->second.auto_sync_enabled != parsed->auto_sync_enabled) ||
                    (it->second.page_id != parsed->page_id) ||
                    (it->second.block_index != parsed->block_index) ||
                    (it->second.cursor_pos != parsed->cursor_pos) ||
                    (it->second.title_preview != parsed->title_preview);
                if (!changed) {
                    return;
                }
                auto updated = *parsed;
                updated.updated_at_ms = QDateTime::currentMSecsSinceEpoch();
                remote_presences_[peer_id] = updated;
                if (outbound_coordinator_) {
                    outbound_coordinator_->setRemoteAutoSyncEnabled(remoteAutoSyncEnabled());
                }
                emit remotePresenceChanged();
            });
    connect(sync_manager_.get(), &network::SyncManager::error,
            this, &SyncController::error);

    inbound_coordinator_ = new SyncInboundCoordinator(this);
    connect(inbound_coordinator_, &SyncInboundCoordinator::applyingIncomingSnapshotsChanged,
            this, &SyncController::applyingIncomingSnapshotsChanged);
    connect(inbound_coordinator_, &SyncInboundCoordinator::applyingIncomingSnapshotsChanged,
            this, &SyncController::notifySyncActivityIfChanged);
    connect(inbound_coordinator_, &SyncInboundCoordinator::incomingSnapshotsApplied,
            this, &SyncController::incomingSnapshotsApplied);
    connect(inbound_coordinator_, &SyncInboundCoordinator::incomingSnapshotsApplied,
            this, &SyncController::holdSyncActivity);
    data_store_ = data_store;
    inbound_coordinator_->setDataStore(data_store_);

    outbound_coordinator_ = new SyncOutboundCoordinator(this);
    outbound_coordinator_->setDataStore(data_store_);
    outbound_coordinator_->setWorkspaceId(workspace_name_);
    outbound_coordinator_->setSyncing(sync_manager_->isSyncing());
    outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
    outbound_coordinator_->setLocalAutoSyncEnabled(local_auto_sync_enabled_);
    outbound_coordinator_->setPairingFlowActive(pairing_flow_active_);
    outbound_coordinator_->setRemoteAutoSyncEnabled(remoteAutoSyncEnabled());
    connect(outbound_coordinator_, &SyncOutboundCoordinator::sendPageSnapshotRequested,
            this, &SyncController::sendPageSnapshot);
    connect(inbound_coordinator_, &SyncInboundCoordinator::incomingSnapshotsApplied,
            outbound_coordinator_, [this]() {
                if (outbound_coordinator_) {
                    outbound_coordinator_->noteIncomingSnapshotsApplied(QStringLiteral("incoming-batch"));
                }
            });
    connect(inbound_coordinator_, &SyncInboundCoordinator::applyingIncomingSnapshotsChanged,
            this, [this]() {
                if (outbound_coordinator_) {
                    outbound_coordinator_->setApplyingIncomingSnapshots(applyingIncomingSnapshots());
                }
            });
    if (data_store) {
        connect(data_store, &DataStore::pageContentPatchRejected,
                outbound_coordinator_, [this](const QStringList&) {
                    if (outbound_coordinator_) {
                        outbound_coordinator_->handleContentPatchRejected();
                    }
                });
    }
}

SyncController::~SyncController() {
    if (sync_manager_) {
        QObject::disconnect(sync_manager_.get(), nullptr, this, nullptr);
        sync_manager_->stop();
    }
    snapshot_parse_pool_.waitForDone();
    sync_manager_.reset();
}

void SyncController::clearDiscoveredPeerFailures(const QString& deviceId) {
    if (deviceId.isEmpty()) {
        return;
    }
    discovered_peer_failure_counts_.remove(deviceId);
}

void SyncController::recordDiscoveredPeerFailure(const QString& deviceId) {
    if (deviceId.isEmpty()) {
        return;
    }

    const auto hasDiscoveredPeer = std::any_of(
        discovered_peers_.cbegin(),
        discovered_peers_.cend(),
        [&deviceId](const QVariant& entry) {
            return entry.toMap().value(QStringLiteral("deviceId")).toString() == deviceId;
        });
    if (!hasDiscoveredPeer) {
        clearDiscoveredPeerFailures(deviceId);
        return;
    }

    const auto failures = discovered_peer_failure_counts_.value(deviceId, 0) + 1;
    if (failures < kDiscoveredPeerFailureThreshold) {
        discovered_peer_failure_counts_.insert(deviceId, failures);
        return;
    }

    removeDiscoveredPeer(deviceId);
}

bool SyncController::removeDiscoveredPeer(const QString& deviceId) {
    clearDiscoveredPeerFailures(deviceId);
    for (auto i = 0; i < discovered_peers_.size(); ++i) {
        const auto existing = discovered_peers_[i].toMap();
        if (existing.value(QStringLiteral("deviceId")).toString() != deviceId) {
            continue;
        }
        discovered_peers_.removeAt(i);
        emit discoveredPeersChanged();
        return true;
    }
    return false;
}

void SyncController::handleIncomingPageSnapshot(const QByteArray& payload, const QJsonObject& parsed) {
    handleIncomingPageSnapshot(payload, parsed, Uuid{}, QString{});
}

void SyncController::handleIncomingPageSnapshot(const QByteArray& payload,
                                                const QJsonObject& parsed,
                                                const Uuid& peerId,
                                                const QString& peerDeviceName) {
    if (sync_snapshot_log_enabled()) {
        const auto hash = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
        qInfo() << "SYNC: received PagesSnapshot bytes=" << payload.size()
                << "hash=" << hash;
    }
    if (sync_profile_enabled()) {
        const auto shape = page_snapshot_shape(parsed);
        qInfo() << "[SYNC_PROFILE] SyncController::receivePageSnapshotShape"
                << "pages=" << shape.pages
                << "fullContentPages=" << shape.full_content_pages
                << "patchPages=" << shape.patch_pages
                << "contentBytes=" << shape.content_bytes
                << "patchBytes=" << shape.patch_bytes;
        log_page_snapshot_deltas("SyncController::receivePageSnapshotDelta", parsed);
    }

    const QString rawPayload = QString::fromUtf8(payload);
    const QString peerIdString = QString::fromStdString(peerId.to_string());
    const QString peerNameTrimmed = peerDeviceName.trimmed();

    // Manifest-only snapshot: lightweight metadata exchange (no file I/O, no content).
    // We respond by sending only the items the peer is missing or has stale.
    if (parsed.value(QStringLiteral("manifestOnly")).toBool(false)) {
        QVariantMap manifestMap;
        manifestMap[QStringLiteral("pageManifest")] =
            parsed.value(QStringLiteral("pageManifest")).toArray().toVariantList();
        manifestMap[QStringLiteral("attachmentManifest")] =
            parsed.value(QStringLiteral("attachmentManifest")).toArray().toVariantList();
        qInfo() << "SYNC: received peer manifest"
                << "pages=" << manifestMap[QStringLiteral("pageManifest")].toList().size()
                << "attachments=" << manifestMap[QStringLiteral("attachmentManifest")].toList().size();
        if (outbound_coordinator_) {
            outbound_coordinator_->handlePeerManifestReceived(manifestMap);
        }
        emit peerManifestReceived(manifestMap);
        return;
    }

    beginInboundSyncActivity();

    const bool hasPreParsed = parsed.contains(QStringLiteral("pages"));

    if (hasPreParsed) {
        auto result = parse_page_snapshot_from_object(parsed, rawPayload);
        result.remote_device_id = peerIdString;
        result.remote_device_name = peerNameTrimmed;
        if (sync_profile_enabled()) {
            qInfo() << "[SYNC_PROFILE] SyncController::handleIncomingPageSnapshot used pre-parsed object, skipped worker parse";
        }
        dispatchParsedPageSnapshot(std::move(result));
        return;
    }

    const qint64 receiveStartMs = sync_profile_enabled() ? QDateTime::currentMSecsSinceEpoch() : 0;

    QPointer<SyncController> guard(this);
    snapshot_parse_pool_.start([guard, payload, receiveStartMs, peerIdString, peerNameTrimmed]() {
        auto result = parse_page_snapshot_payload(payload);
        result.remote_device_id = peerIdString;
        result.remote_device_name = peerNameTrimmed;
        if (!guard) {
            return;
        }

        const qint64 elapsedMs = sync_profile_enabled() && receiveStartMs > 0
            ? (QDateTime::currentMSecsSinceEpoch() - receiveStartMs)
            : 0;

        QMetaObject::invokeMethod(
            guard,
            [guard, result = std::move(result), elapsedMs]() mutable {
                if (!guard) {
                    return;
                }
                if (sync_profile_enabled() && elapsedMs > 0) {
                    qInfo() << "[SYNC_PROFILE] SyncController::handleIncomingPageSnapshot receive_to_dispatch_ms=" << elapsedMs;
                }
                guard->dispatchParsedPageSnapshot(std::move(result));
            },
            Qt::QueuedConnection);
    });
}

void SyncController::dispatchParsedPageSnapshot(ParsedPageSnapshot result) {
    if (!result.valid) {
        if (!result.raw_payload.isEmpty()) {
            qWarning() << "SYNC: invalid PagesSnapshot JSON";
            emit pageSnapshotReceived(result.raw_payload);
        } else {
            qWarning() << "SYNC: PagesSnapshot missing pages array";
        }
        finishInboundSyncActivity();
        return;
    }

    if (result.manifest_only) {
        if (outbound_coordinator_) {
            outbound_coordinator_->handlePeerManifestReceived(result.manifest);
        }
        emit peerManifestReceived(result.manifest);
        finishInboundSyncActivity();
        return;
    }

    emit pageSnapshotReceived(result.raw_payload);
    network::write_sync_trace(QStringLiteral("snapshot_parse_done"), {
        {QStringLiteral("pages"), result.pages.size()},
        {QStringLiteral("attachments"), result.attachments.size()},
        {QStringLiteral("deletedPages"), result.deleted_pages.size()},
        {QStringLiteral("bytes"), result.raw_payload.toUtf8().size()},
    });

    if (!result.attachments.isEmpty()) {
        emit attachmentSnapshotReceivedAttachments(result.attachments);
    }

    QVariantList pagesToApply = result.pages;
    if (!result.pages.isEmpty()) {
        QVariantList enrichedPages;
        enrichedPages.reserve(result.pages.size());
        for (const auto& entry : result.pages) {
            auto page = entry.toMap();
            if (!result.remote_device_name.isEmpty()) {
                page.insert(QStringLiteral("remoteDeviceName"), result.remote_device_name);
            }
            if (!result.remote_device_id.isEmpty()) {
                page.insert(QStringLiteral("remoteDeviceId"), result.remote_device_id);
            }
            enrichedPages.append(page);
        }
        emit pageSnapshotReceivedPages(enrichedPages);
        pagesToApply = enrichedPages;
    } else {
        emit pageSnapshotReceivedPages(result.pages);
    }

    if (!result.blocks.isEmpty()) {
        emit blockSnapshotReceivedBlocks(result.blocks);
    }

    if (!result.deleted_pages.isEmpty()) {
        emit deletedPageSnapshotReceivedPages(result.deleted_pages);
    }

    if (!result.notebooks.isEmpty()) {
        emit notebookSnapshotReceivedNotebooks(result.notebooks);
    }

    if (!result.deleted_notebooks.isEmpty()) {
        emit deletedNotebookSnapshotReceivedNotebooks(result.deleted_notebooks);
    }

    if (apply_incoming_enabled_ && inbound_coordinator_) {
        network::write_sync_trace(QStringLiteral("inbound_enqueue"), {
            {QStringLiteral("pages"), pagesToApply.size()},
            {QStringLiteral("attachments"), result.attachments.size()},
            {QStringLiteral("deletedPages"), result.deleted_pages.size()},
        });
        inbound_coordinator_->enqueueSnapshot(result.attachments,
                                             pagesToApply,
                                             result.deleted_pages,
                                             result.notebooks,
                                             result.deleted_notebooks,
                                             result.blocks);
    }
    finishInboundSyncActivity();
}

bool SyncController::isSyncing() const {
    return sync_manager_->isSyncing();
}

QObject* SyncController::dataStore() const {
    return data_store_;
}

void SyncController::setDataStore(QObject* store) {
    if (data_store_ == store) {
        return;
    }
    data_store_ = store;
    if (inbound_coordinator_) {
        inbound_coordinator_->setDataStore(store);
    }
    if (outbound_coordinator_) {
        outbound_coordinator_->setDataStore(store);
    }
    emit dataStoreChanged();
}

bool SyncController::applyIncomingEnabled() const {
    return apply_incoming_enabled_;
}

void SyncController::setApplyIncomingEnabled(bool enabled) {
    if (apply_incoming_enabled_ == enabled) {
        return;
    }
    apply_incoming_enabled_ = enabled;
    emit applyIncomingEnabledChanged();
}

bool SyncController::applyingIncomingSnapshots() const {
    return inbound_coordinator_ ? inbound_coordinator_->applyingIncomingSnapshots() : false;
}

bool SyncController::syncActivity() const {
    return pending_snapshot_parses_ > 0 ||
           applyingIncomingSnapshots() ||
           sync_activity_hold_;
}

void SyncController::beginInboundSyncActivity() {
    ++pending_snapshot_parses_;
    sync_activity_hold_timer_.stop();
    sync_activity_hold_ = true;
    notifySyncActivityIfChanged();
}

void SyncController::finishInboundSyncActivity() {
    pending_snapshot_parses_ = std::max(0, pending_snapshot_parses_ - 1);
    holdSyncActivity();
}

void SyncController::holdSyncActivity() {
    sync_activity_hold_ = true;
    sync_activity_hold_timer_.start();
    notifySyncActivityIfChanged();
}

void SyncController::notifySyncActivityIfChanged() {
    const auto active = syncActivity();
    if (notified_sync_activity_ == active) {
        return;
    }
    notified_sync_activity_ = active;
    emit syncActivityChanged();
}

bool SyncController::localAutoSyncEnabled() const {
    return local_auto_sync_enabled_;
}

void SyncController::setLocalAutoSyncEnabled(bool enabled) {
    if (local_auto_sync_enabled_ == enabled) {
        return;
    }
    local_auto_sync_enabled_ = enabled;
    if (outbound_coordinator_) {
        outbound_coordinator_->setLocalAutoSyncEnabled(enabled);
    }
    emit localAutoSyncEnabledChanged();
}

bool SyncController::pairingFlowActive() const {
    return pairing_flow_active_;
}

void SyncController::setPairingFlowActive(bool active) {
    if (pairing_flow_active_ == active) {
        return;
    }
    pairing_flow_active_ = active;
    if (outbound_coordinator_) {
        outbound_coordinator_->setPairingFlowActive(active);
    }
    emit pairingFlowActiveChanged();
}

int SyncController::peerCount() const {
    return sync_manager_->connectedPeerCount();
}

QStringList SyncController::peers() const {
    QStringList result;
    // Would enumerate connected peers
    return result;
}

bool SyncController::isConfigured() const {
    return configured_;
}

QString SyncController::workspaceId() const {
    return workspace_name_;
}

QString SyncController::workspaceName() const {
    return workspace_name_;
}

QString SyncController::deviceName() const {
    return device_name_;
}

QVariantList SyncController::discoveredPeers() const {
    return discovered_peers_;
}

bool SyncController::remoteAutoSyncEnabled() const {
    return std::any_of(remote_presences_.begin(), remote_presences_.end(),
                       [](const auto& entry) { return entry.second.auto_sync_enabled; });
}

QString SyncController::remoteCursorPageId() const {
    const auto* latest = newest_presence(remote_presences_);
    if (!latest) return QString{};
    return latest->page_id;
}

int SyncController::remoteCursorBlockIndex() const {
    const auto* latest = newest_presence(remote_presences_);
    if (!latest) return -1;
    return latest->block_index;
}

int SyncController::remoteCursorPos() const {
    const auto* latest = newest_presence(remote_presences_);
    if (!latest) return -1;
    return latest->cursor_pos;
}

QVariantList SyncController::remoteCursors() const {
    QVariantList out;
    out.reserve(static_cast<int>(remote_presences_.size()));
    std::vector<std::pair<Uuid, SyncPresence>> ordered;
    ordered.reserve(remote_presences_.size());
    for (const auto& entry : remote_presences_) {
        ordered.push_back(entry);
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        if (a.second.updated_at_ms != b.second.updated_at_ms) {
            return a.second.updated_at_ms > b.second.updated_at_ms;
        }
        return a.first.to_string() < b.first.to_string();
    });

    for (const auto& [peerId, presence] : ordered) {
        QVariantMap cursor;
        cursor.insert(QStringLiteral("deviceId"), QString::fromStdString(peerId.to_string()));
        cursor.insert(QStringLiteral("pageId"), presence.page_id);
        cursor.insert(QStringLiteral("blockIndex"), presence.block_index);
        cursor.insert(QStringLiteral("cursorPos"), presence.cursor_pos);
        cursor.insert(QStringLiteral("autoSyncEnabled"), presence.auto_sync_enabled);
        cursor.insert(QStringLiteral("titlePreview"), presence.title_preview);
        out.append(cursor);
    }
    return out;
}

bool SyncController::configureInternal(const QString& workspaceId,
                                       const QString& deviceName,
                                       bool persist_settings,
                                       bool use_persisted_device_id) {
    const auto resolvedWorkspaceName = workspaceId.trimmed();
    if (resolvedWorkspaceName.isEmpty()) {
        emit error("Workspace name is required");
        return false;
    }
    
    const QString resolved_name = deviceName.isEmpty()
        ? QStringLiteral("This Device")
        : deviceName.trimmed();
    QSettings settings;
    const auto device_id = use_persisted_device_id
        ? get_or_create_device_id(settings)
        : Uuid::generate();
    crypto::KeyPair keys;
    if (use_persisted_device_id) {
        const auto uuid_bytes = device_id.bytes();
        const std::vector<uint8_t> seed_input(uuid_bytes.begin(), uuid_bytes.end());
        const auto hashed = crypto::hash(seed_input, crypto::SEED_SIZE);
        crypto::Seed seed{};
        for (size_t i = 0; i < seed.size() && i < hashed.size(); ++i) {
            seed[i] = hashed[i];
        }
        keys = crypto::keypair_from_seed(seed);
    } else {
        keys = crypto::generate_keypair();
    }
    const auto previousWorkspaceName = workspace_name_;
    workspace_name_ = resolvedWorkspaceName;
    device_name_ = resolved_name;
    if (previousWorkspaceName != workspace_name_) {
        qInfo() << "SYNC: workspace name changed"
                << "from=" << previousWorkspaceName
                << "to=" << workspace_name_;
    }
    if (persist_settings) {
        settings.remove(QStringLiteral("sync/workspace_id"));
        persist_setting(settings, kSettingsWorkspaceName, workspace_name_);
        persist_setting(settings, kSettingsDeviceName, resolved_name);
    } else if (qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC")) {
        qInfo() << "SYNC: configureInternal transient"
                << "workspace=" << workspace_name_
                << "device=" << resolved_name;
    }
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    const auto userName = store ? store->currentUserName() : QString{};
    sync_manager_->initialize(keys, workspace_name_, resolved_name, device_id, userName);
    if (outbound_coordinator_) {
        outbound_coordinator_->setWorkspaceId(workspace_name_);
        outbound_coordinator_->resetSessionState();
        outbound_coordinator_->setRemoteAutoSyncEnabled(false);
    }
    configured_ = true;
    discovered_peers_.clear();
    discovered_peer_failure_counts_.clear();
    emit discoveredPeersChanged();
    emit configuredChanged();
    emit workspaceNameChanged();
    emit deviceNameChanged();
    remote_presences_.clear();
    if (outbound_coordinator_) {
        outbound_coordinator_->setRemoteAutoSyncEnabled(false);
    }
    emit remotePresenceChanged();
    return true;
}

bool SyncController::configure(const QString& workspaceId, const QString& deviceName) {
    return configureInternal(workspaceId, deviceName, true, true);
}

bool SyncController::configureTransient(const QString& workspaceId, const QString& deviceName) {
    return configureInternal(workspaceId, deviceName, false, true);
}

bool SyncController::configureTransientEphemeral(const QString& workspaceId, const QString& deviceName) {
    return configureInternal(workspaceId, deviceName, false, false);
}

bool SyncController::saveIdentity(const QString& workspaceId, const QString& deviceName) {
    const auto resolvedWorkspaceName = workspaceId.trimmed();
    const auto resolvedDeviceName = deviceName.trimmed().isEmpty()
        ? QStringLiteral("This Device")
        : deviceName.trimmed();
    if (resolvedWorkspaceName.isEmpty()) {
        emit error("Workspace name is required");
        return false;
    }

    const auto wasSyncing = sync_manager_->isSyncing();
    const auto workspaceChanged = workspace_name_ != resolvedWorkspaceName;
    const auto deviceChanged = device_name_ != resolvedDeviceName;

    qInfo() << "SYNC: saveIdentity"
            << "workspace_changed=" << workspaceChanged
            << "device_changed=" << deviceChanged
            << "was_syncing=" << wasSyncing
            << "workspace=" << resolvedWorkspaceName
            << "device=" << resolvedDeviceName;

    if (wasSyncing && (workspaceChanged || deviceChanged)) {
        stopSync();
    }

    if (!configureInternal(resolvedWorkspaceName, resolvedDeviceName, true, true)) {
        return false;
    }

    if (wasSyncing && !startSync()) {
        return false;
    }

    return true;
}

void SyncController::setWorkspaceName(const QString& workspaceName) {
    const auto trimmed = workspaceName.trimmed();
    if (workspace_name_ == trimmed) {
        return;
    }

    const auto previousWorkspaceName = workspace_name_;
    workspace_name_ = trimmed;
    qInfo() << "SYNC: workspace name changed"
            << "from=" << previousWorkspaceName
            << "to=" << workspace_name_;
    QSettings settings;
    persist_setting(settings, kSettingsWorkspaceName, workspace_name_);
    if (outbound_coordinator_) {
        outbound_coordinator_->setWorkspaceId(workspace_name_);
        outbound_coordinator_->resetSessionState();
    }
    emit workspaceNameChanged();
}

void SyncController::setDeviceName(const QString& deviceName) {
    const auto trimmed = deviceName.trimmed().isEmpty()
        ? QStringLiteral("This Device")
        : deviceName.trimmed();
    if (device_name_ == trimmed) {
        return;
    }

    device_name_ = trimmed;
    QSettings settings;
    persist_setting(settings, kSettingsDeviceName, device_name_);
    emit deviceNameChanged();
}

bool SyncController::tryAutoStart(const QString& defaultDeviceName) {
    QSettings settings;
    const auto workspaceName = settings.value(QString::fromLatin1(kSettingsWorkspaceName)).toString();
    if (workspaceName.isEmpty()) {
        return false;
    }
    const auto deviceName = settings.value(QString::fromLatin1(kSettingsDeviceName), defaultDeviceName).toString();
    if (!configure(workspaceName, deviceName)) {
        return false;
    }
    return startSync();
}

bool SyncController::startSync() {
    if (!configured_) {
        emit error("Sync not configured");
        return false;
    }
    static constexpr uint16_t preferred_port = 47888;
    const auto started = sync_manager_->start(preferred_port);
    if (outbound_coordinator_) {
        outbound_coordinator_->setSyncing(sync_manager_->isSyncing());
        outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
    }
    return started;
}

bool SyncController::startPairingListener(const QString& defaultDeviceName) {
    if (sync_manager_->isSyncing()) {
        return true;
    }
    const auto name = defaultDeviceName.isEmpty()
        ? QStringLiteral("This Device")
        : defaultDeviceName;
    QSettings settings;
    const auto device_id = get_or_create_device_id(settings);
    const auto uuid_bytes = device_id.bytes();
    const std::vector<uint8_t> seed_input(uuid_bytes.begin(), uuid_bytes.end());
    const auto hashed = crypto::hash(seed_input, crypto::SEED_SIZE);
    crypto::Seed seed{};
    for (size_t i = 0; i < seed.size() && i < hashed.size(); ++i) {
        seed[i] = hashed[i];
    }
    const auto keys = crypto::keypair_from_seed(seed);
    device_name_ = name;
    emit deviceNameChanged();
    // Unconfigured listener uses an empty workspace name and does not advertise/browse.
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    const auto userName = store ? store->currentUserName() : QString{};
    sync_manager_->initialize(keys, QString{}, name, device_id, userName);
    static constexpr uint16_t preferred_port = 47888;
    return sync_manager_->start(preferred_port);
}

void SyncController::stopSync() {
    sync_manager_->stop();
    if (!remote_presences_.empty()) {
        remote_presences_.clear();
        emit remotePresenceChanged();
    }
    if (outbound_coordinator_) {
        outbound_coordinator_->setSyncing(false);
        outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
        outbound_coordinator_->setRemoteAutoSyncEnabled(false);
    }
}

void SyncController::connectToPeer(const QString& deviceId,
                                   const QString& host,
                                   int port) {
    auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed) {
        emit error("Invalid peer ID");
        return;
    }

    QSettings settings;
    const auto stored = settings.value(QString::fromLatin1(kSettingsDeviceId)).toString();
    if (!stored.isEmpty()) {
        auto parsedLocal = Uuid::parse(stored.toStdString());
        if (parsedLocal && *parsedLocal == *parsed) {
            return;
        }
    }

    if (port <= 0 || port > 65535) {
        emit error("Invalid peer port");
        return;
    }
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty()) {
        emit error("Invalid peer host");
        return;
    }
    qInfo() << "SYNC: connectToPeer deviceId=" << deviceId << "host=" << trimmedHost << "port=" << port;
    sync_manager_->connectToEndpoint(*parsed, trimmedHost,
                                     static_cast<uint16_t>(port),
                                     false);
}

QString SyncController::requestDirectShare(const QString& deviceId,
                                           const QString& host,
                                           int port,
                                           const QString& userName) {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    const auto trimmedHost = host.trimmed();
    const auto trimmedUserName = userName.trimmed();
    if (!parsed || trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        emit error(QStringLiteral("Invalid share device endpoint"));
        return {};
    }
    if (trimmedUserName.isEmpty()) {
        emit error(QStringLiteral("Set a username before pairing with another user"));
        return {};
    }
    if (!sync_manager_->isSyncing()) {
        emit error(QStringLiteral("Sync must be running to discover shared users"));
        return {};
    }

    const auto channelId = QString::fromStdString(Uuid::generate().to_string());
    pending_direct_share_request_ = PendingDirectShareRequest{
        *parsed, channelId, trimmedUserName, false};
    sync_manager_->connectToEndpoint(
        *parsed, trimmedHost, static_cast<uint16_t>(port), false, true);
    sendPendingDirectShareRequest(*parsed);
    return channelId;
}

bool SyncController::respondToDirectShare(const QString& deviceId,
                                          const QString& shareChannelId,
                                          const QString& userName,
                                          bool accepted,
                                          bool blocked,
                                          const QString& reason) {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed || shareChannelId.trimmed().isEmpty()) {
        emit error(QStringLiteral("Invalid direct share request"));
        return false;
    }

    if (!pending_direct_share_response_ ||
        pending_direct_share_response_->device_id != *parsed ||
        pending_direct_share_response_->channel_id != shareChannelId.trimmed()) {
        return sync_manager_->sendDirectShareResponse(
            *parsed, shareChannelId, userName, accepted, blocked, reason);
    }

    auto& response = *pending_direct_share_response_;
    response.user_name = userName;
    response.reason = reason;
    response.accepted = accepted;
    response.blocked = blocked;
    response.decision_set = true;

    if (sendPendingDirectShareResponse(*parsed)) {
        return true;
    }

    if (response.host.trimmed().isEmpty() || response.port == 0) {
        return false;
    }
    sync_manager_->connectToEndpoint(
        *parsed, response.host, response.port, false, true);
    sendPendingDirectShareResponse(*parsed);
    return true;
}

void SyncController::connectDirectSharePeer(const QString& deviceId,
                                            const QString& host,
                                            int port) {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    const auto trimmedHost = host.trimmed();
    if (!parsed || trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        emit error(QStringLiteral("Invalid shared user endpoint"));
        return;
    }
    sync_manager_->connectToEndpoint(
        *parsed, trimmedHost, static_cast<uint16_t>(port), false, true);
}

bool SyncController::sendDirectSharePayload(const QString& deviceId,
                                            const QString& shareChannelId,
                                            const QString& jsonPayload) {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed || shareChannelId.trimmed().isEmpty() || jsonPayload.isEmpty()) {
        return false;
    }
    const auto bytes = jsonPayload.toUtf8();
    return sync_manager_->sendDirectSharePayload(
        *parsed, shareChannelId,
        std::vector<uint8_t>(bytes.begin(), bytes.end()));
}

void SyncController::sendPendingDirectShareRequest(const Uuid& deviceId) {
    if (!pending_direct_share_request_ ||
        pending_direct_share_request_->device_id != deviceId ||
        pending_direct_share_request_->sent) {
        return;
    }
    pending_direct_share_request_->sent =
        sync_manager_->sendDirectShareRequest(
            deviceId,
            pending_direct_share_request_->channel_id,
            pending_direct_share_request_->user_name);
}

bool SyncController::sendPendingDirectShareResponse(const Uuid& deviceId) {
    if (!pending_direct_share_response_ ||
        pending_direct_share_response_->device_id != deviceId ||
        !pending_direct_share_response_->decision_set) {
        return false;
    }

    const auto& response = *pending_direct_share_response_;
    if (!sync_manager_->sendDirectShareResponse(
            deviceId,
            response.channel_id,
            response.user_name,
            response.accepted,
            response.blocked,
            response.reason)) {
        return false;
    }
    pending_direct_share_response_.reset();
    return true;
}

void SyncController::connectToHost(const QString& host) {
    connectToHostWithPort(host, 47888);
}

void SyncController::connectToHostWithPort(const QString& host, int port) {
    if (port <= 0 || port > 65535) {
        emit error("Invalid peer port");
        return;
    }
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty()) {
        emit error("Invalid peer host");
        return;
    }
    qInfo() << "SYNC: connectToHost host=" << trimmedHost << "port=" << port;
    sync_manager_->connectToEndpoint(Uuid::generate(), trimmedHost,
                                     static_cast<uint16_t>(port),
                                     true,
                                     false);
}

bool SyncController::requestDevicePairing(const QString& deviceId,
                                          const QString& host,
                                          int port) {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    const auto trimmedHost = host.trimmed();
    if (!parsed || trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        emit error(QStringLiteral("Invalid device endpoint"));
        return false;
    }
    if (!sync_manager_->isSyncing() || workspace_name_.isEmpty()) {
        emit error(QStringLiteral("Sync must be configured before pairing a device"));
        return false;
    }

    pending_device_pairing_request_ = PendingDevicePairingRequest{*parsed, false};
    sync_manager_->connectToEndpoint(
        *parsed, trimmedHost, static_cast<uint16_t>(port), false, true);
    sendPendingDevicePairingRequest(*parsed);
    return true;
}

void SyncController::sendPendingDevicePairingRequest(const Uuid& deviceId) {
    if (!pending_device_pairing_request_ ||
        pending_device_pairing_request_->device_id != deviceId ||
        pending_device_pairing_request_->sent ||
        !sync_manager_->isPeerConnected(deviceId)) {
        return;
    }
    sync_manager_->sendPairingRequest(deviceId, workspace_name_);
    pending_device_pairing_request_->sent = true;
}

void SyncController::sendPairingResponse(const QString& deviceId,
                                        bool accepted,
                                        const QString& reason,
                                        const QString& workspaceId) {
    auto parsedPeer = Uuid::parse(deviceId.toStdString());
    const auto workspaceName = workspaceId.trimmed();
    if (!parsedPeer || workspaceName.isEmpty()) {
        emit error("Invalid pairing response parameters");
        return;
    }
    sync_manager_->sendPairingResponse(*parsedPeer, accepted, reason, workspaceName);
}

void SyncController::approvePeer(const QString& deviceId, bool approved) {
    auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed) {
        emit error("Invalid peer ID");
        return;
    }
    sync_manager_->approvePeer(*parsed, approved);
}

void SyncController::unpairDevice(const QString& deviceId) {
    const auto trimmed = deviceId.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }

    auto* store = qobject_cast<DataStore*>(data_store_.data());

    QString deviceName;
    QString lastHost;
    if (store) {
        for (const auto& entry : store->getPairedDevices()) {
            const auto device = entry.toMap();
            if (device.value(QStringLiteral("deviceId")).toString() == trimmed) {
                deviceName = device.value(QStringLiteral("deviceName")).toString();
                lastHost = device.value(QStringLiteral("host")).toString();
                break;
            }
        }
    }

    // Notify the peer before trust removal tears the connection down.
    if (const auto parsed = Uuid::parse(trimmed.toStdString())) {
        sync_manager_->sendUnpair(*parsed);
    }

    if (store) {
        store->addUnpairedDevice(trimmed, deviceName, lastHost);
        store->removePairedDevice(trimmed);
    }
}

int SyncController::listeningPort() const {
    return static_cast<int>(sync_manager_->listeningPort());
}

bool SyncController::isPeerConnected(const QString& deviceId) const {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed) {
        return false;
    }
    return sync_manager_->isPeerConnected(*parsed);
}

void SyncController::sendPageSnapshot(const QString& jsonPayload) {
    if (jsonPayload.isEmpty()) {
        return;
    }
    holdSyncActivity();
    auto bytes = jsonPayload.toUtf8();
    if (sync_snapshot_log_enabled()) {
        auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        qInfo() << "SYNC: sendPageSnapshot bytes=" << bytes.size()
                 << "hash=" << hash;
    }
    if (sync_profile_enabled()) {
        const auto doc = QJsonDocument::fromJson(bytes);
        if (doc.isObject()) {
            const auto shape = page_snapshot_shape(doc.object());
            qInfo() << "[SYNC_PROFILE] SyncController::sendPageSnapshotShape"
                    << "manifestOnly=" << doc.object().value(QStringLiteral("manifestOnly")).toBool(false)
                    << "full=" << doc.object().value(QStringLiteral("full")).toBool(false)
                    << "pages=" << shape.pages
                    << "fullContentPages=" << shape.full_content_pages
                    << "patchPages=" << shape.patch_pages
                    << "contentBytes=" << shape.content_bytes
                    << "patchBytes=" << shape.patch_bytes;
            log_page_snapshot_deltas("SyncController::sendPageSnapshotDelta", doc.object());
        }
    }
    std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    network::write_sync_trace(QStringLiteral("snapshot_send_requested"), {
        {QStringLiteral("bytes"), bytes.size()},
    });
    sync_manager_->sendPageSnapshot(payload);
}

void SyncController::flushPendingIncomingSnapshots() {
    if (inbound_coordinator_) {
        inbound_coordinator_->flushPendingIncomingSnapshots();
    }
}

void SyncController::resetPendingIncomingSnapshots() {
    if (inbound_coordinator_) {
        inbound_coordinator_->resetPendingIncomingSnapshots();
    }
}

void SyncController::notifyLocalContentChanged() {
    if (outbound_coordinator_) {
        outbound_coordinator_->notifyLocalContentChanged();
    }
}

void SyncController::requestManualSync() {
    if (outbound_coordinator_) {
        outbound_coordinator_->requestManualSync();
    }
}

void SyncController::flushPendingSend() {
    if (outbound_coordinator_) {
        outbound_coordinator_->flushPendingSend();
    }
}

void SyncController::resetSyncSessionState() {
    resetPendingIncomingSnapshots();
    if (outbound_coordinator_) {
        outbound_coordinator_->resetSessionState();
    }
}

void SyncController::sendPresence(const QString& pageId,
                                  int blockIndex,
                                  int cursorPos,
                                  bool autoSyncEnabled,
                                  const QString& titlePreview) {
    SyncPresence presence;
    presence.auto_sync_enabled = autoSyncEnabled;
    presence.page_id = pageId;
    presence.block_index = blockIndex;
    presence.cursor_pos = cursorPos;
    presence.title_preview = titlePreview;
    const auto bytes = serializeSyncPresence(presence);
    if (qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC")) {
        qInfo() << "SYNC: sendPresence pageId=" << pageId
                << "blockIndex=" << blockIndex
                << "cursorPos=" << cursorPos
                << "autoSyncEnabled=" << autoSyncEnabled
                << "titlePreview=" << titlePreview;
    }
    const std::vector<uint8_t> payload(bytes.begin(), bytes.end());
    sync_manager_->sendPresenceUpdate(payload);
}

} // namespace zinc::ui
