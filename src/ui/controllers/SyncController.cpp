#include "ui/controllers/SyncController.hpp"
#include <utility>
#include <QRandomGenerator>
#include "ui/DataStore.hpp"
#include "ui/DeviceIdentity.hpp"
#include "core/types.hpp"
#include "crypto/keys.hpp"
#include "ui/controllers/SyncInboundCoordinator.hpp"
#include "ui/controllers/SyncOutboundCoordinator.hpp"
#include "ui/controllers/sync_presence.hpp"
#include "network/hello_policy.hpp"
#include "network/network_ports.hpp"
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
constexpr const char* kSettingsSyncEnabled = "Sync/syncEnabled";
constexpr qsizetype kPatchPreviewMaxChars = 512;
constexpr int kDiscoveredPeerFailureThreshold = 3;

// Receipt outcome codes are protocol data; this is their label in copy statuses.
QString documentOutcomeLabel(const QString& code) {
    //: Copy status detail: the receiving device created the document
    if (code == "created") return SyncController::tr("created");
    //: Copy status detail: the receiving device updated its copy
    if (code == "updated") return SyncController::tr("updated");
    //: Copy status detail: the receiving device already had this version
    if (code == "current") return SyncController::tr("current");
    //: Copy status detail: the receiving device kept this as a separate version
    if (code == "version") return SyncController::tr("version");
    //: Copy status detail: the receiving device deleted its copy
    if (code == "deleted") return SyncController::tr("deleted");
    //: Copy status detail: the receiving device kept its deletion
    if (code == "kept") return SyncController::tr("kept");
    return code;
}

bool persist_setting(QSettings& settings, const char* key, const QVariant& value) {
    settings.setValue(QString::fromLatin1(key), value);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

std::unique_ptr<QSettings> sync_settings_for_store(QObject* store) {
    const auto* dataStore = qobject_cast<DataStore*>(store);
    if (dataStore && !dataStore->syncSettingsPath().isEmpty()) {
        return std::make_unique<QSettings>(dataStore->syncSettingsPath(), QSettings::IniFormat);
    }
    return std::make_unique<QSettings>();
}

QString device_id_key_for_store(QObject* store) {
    const auto* dataStore = qobject_cast<DataStore*>(store);
    const auto storageId = dataStore ? dataStore->workspaceStorageId() : QString{};
    return storageId.isEmpty() ? QString::fromLatin1(kSettingsDeviceId)
        : QStringLiteral("sync/workspace_devices/%1/device_id").arg(storageId);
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

QString device_name_in(const QVariantList& devices, const QString& device_id) {
    const auto it = std::find_if(devices.cbegin(), devices.cend(), [&](const QVariant& entry) {
        return entry.toMap().value(QStringLiteral("deviceId")).toString() == device_id;
    });
    return it != devices.cend() ? it->toMap().value(QStringLiteral("deviceName")).toString() : QString{};
}

QString paired_device_name(DataStore* store, const QString& device_id) {
    return store ? device_name_in(store->getPairedDevices(), device_id) : QString{};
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

std::map<Uuid, QString> peer_legacy_names_from_store(DataStore* store) {
    std::map<Uuid, QString> names;
    if (!store) return names;
    for (const auto& entry : store->getPairedDevices()) {
        const auto device = entry.toMap();
        const auto parsed = Uuid::parse(device.value(QStringLiteral("deviceId")).toString().toStdString());
        const auto name = device.value(QStringLiteral("workspaceName")).toString().trimmed();
        if (parsed && network::is_valid_legacy_workspace_name(name)) names[*parsed] = name;
    }
    return names;
}

QStringList paired_legacy_names(DataStore* store) {
    QStringList names;
    if (!store) return names;
    for (const auto& entry : store->getPairedDevices()) {
        names.append(entry.toMap().value(QStringLiteral("workspaceName")).toString());
    }
    return names;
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

QVariantMap manifest_from_object(const QJsonObject& obj) {
    return {
        {QStringLiteral("pageManifest"), obj.value(QStringLiteral("pageManifest")).toArray().toVariantList()},
        {QStringLiteral("attachmentManifest"),
         obj.value(QStringLiteral("attachmentManifest")).toArray().toVariantList()},
        {QStringLiteral("deletedPagesDigest"), obj.value(QStringLiteral("deletedPagesDigest")).toString()},
        {QStringLiteral("deletedNotebooksDigest"), obj.value(QStringLiteral("deletedNotebooksDigest")).toString()},
    };
}

ParsedPageSnapshot parse_page_snapshot_from_object(const QJsonObject& obj, const QString& rawPayload) {
    ParsedPageSnapshot result;
    result.raw_payload = rawPayload;
    if (obj.value(QStringLiteral("manifestOnly")).toBool(false)) {
        result.valid = true;
        result.manifest_only = true;
        result.manifest = manifest_from_object(obj);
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
        result.manifest = manifest_from_object(obj);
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
    init();
    setDataStore(DataStore::sharedInstance(nullptr));
}

SyncController::SyncController(DataStore* dataStore, QObject* parent)
    : QObject(parent)
    , sync_manager_(std::make_unique<network::SyncManager>(this))
{
    init();
    setDataStore(dataStore);
}

void SyncController::init() {
    snapshot_parse_pool_.setMaxThreadCount(1);
    snapshot_parse_pool_.setExpiryTimeout(-1);
    sync_activity_hold_timer_.setSingleShot(true);
    sync_activity_hold_timer_.setInterval(400);
    connect(&sync_activity_hold_timer_, &QTimer::timeout, this, [this]() {
        sync_activity_hold_ = false;
        notifySyncActivityIfChanged();
    });
    document_auto_sync_timer_.setSingleShot(true);
    connect(&document_auto_sync_timer_, &QTimer::timeout, this, [this]() { runAutomaticDocumentSync(); });
    connect(this, &SyncController::documentTransferBusyChanged, this, [this]() {
        if (documentTransferBusy() || !document_auto_sync_pending_) return;
        document_auto_sync_pending_ = false;
        scheduleAutomaticDocumentSync();
    });

    sync_manager_->setCompatibilityInfo(QString{}, DataStore::kCurrentSchemaVersion);
    connect(sync_manager_.get(), &network::SyncManager::documentPayloadReceived,
            this, [this](const Uuid& peer, const QByteArray& payload) {
                auto* store = qobject_cast<DataStore*>(data_store_.data());
                if (!store || !apply_incoming_enabled_ || pairing_flow_active_) return;
                const auto session = store->attachmentSessionId();
                const auto generation = snapshot_session_generation_;
                const QPointer<network::Connection> connection = sync_manager_->documentConnection(peer);
                QMetaObject::invokeMethod(this, [this, peer, payload, session, generation, connection] {
                    if (snapshot_session_generation_ != generation || !apply_incoming_enabled_
                        || pairing_flow_active_ || !connection
                        || sync_manager_->documentConnection(peer) != connection) return;
                    const QPointer<DataStore> current = qobject_cast<DataStore*>(data_store_.data());
                    if (!current || current->attachmentSessionId() != session) return;
                    const auto outcome = current->applyIncomingDocument(payload, session);
                    const bool accepted = !outcome.isEmpty();
                    if (snapshot_session_generation_ != generation || !connection
                        || sync_manager_->documentConnection(peer) != connection
                        || !current || current->attachmentSessionId() != session) return;
                    const auto copy = QJsonDocument::fromJson(payload).object();
                    const auto token = copy.value("transferId").toString();
                    if (QUuid(token).isNull() || QUuid(token).toString(QUuid::WithoutBraces) != token) return;
                    const QJsonObject receipt{{"transferId", token}, {"documentId", copy.value("documentId")},
                        {"contentHash", copy.value("contentHash")}, {"accepted", accepted}, {"outcome", outcome}};
                    sync_manager_->sendDocumentReceipt(peer, QJsonDocument(receipt).toJson(QJsonDocument::Compact));
                }, Qt::QueuedConnection);
            });
    connect(sync_manager_.get(), &network::SyncManager::documentOfferReceived,
            this, [this](const Uuid& peer, const QByteArray& payload) {
                const auto* store = qobject_cast<DataStore*>(data_store_.data());
                if (!store || !apply_incoming_enabled_ || pairing_flow_active_) return;
                const auto session = store->attachmentSessionId();
                const auto generation = snapshot_session_generation_;
                const QPointer<network::Connection> connection = sync_manager_->documentConnection(peer);
                QMetaObject::invokeMethod(this, [this, peer, payload, session, generation, connection] {
                    const auto* store = qobject_cast<DataStore*>(data_store_.data());
                    if (!store || store->attachmentSessionId() != session || generation != snapshot_session_generation_
                        || !apply_incoming_enabled_ || pairing_flow_active_ || !connection
                        || sync_manager_->documentConnection(peer) != connection) return;
                    handleDocumentOffer(peer, payload);
                }, Qt::QueuedConnection);
            });
    connect(sync_manager_.get(), &network::SyncManager::documentChunkReceived,
            this, [this](const Uuid& peer, const QByteArray& payload) {
                const auto* store = qobject_cast<DataStore*>(data_store_.data());
                if (!store || !apply_incoming_enabled_ || pairing_flow_active_) return;
                const auto session = store->attachmentSessionId();
                const auto generation = snapshot_session_generation_;
                const QPointer<network::Connection> connection = sync_manager_->documentConnection(peer);
                QMetaObject::invokeMethod(this, [this, peer, payload, session, generation, connection] {
                    const auto* store = qobject_cast<DataStore*>(data_store_.data());
                    if (!store || store->attachmentSessionId() != session || generation != snapshot_session_generation_
                        || !apply_incoming_enabled_ || pairing_flow_active_ || !connection
                        || sync_manager_->documentConnection(peer) != connection) return;
                    handleDocumentChunk(peer, payload);
                }, Qt::QueuedConnection);
            });
    connect(sync_manager_.get(), &network::SyncManager::documentReceiptReceived,
            this, [this](const Uuid& peer, const QByteArray& payload) {
                const auto receipt = QJsonDocument::fromJson(payload).object();
                const auto token = receipt.value("transferId").toString();
                const auto* store = qobject_cast<DataStore*>(data_store_.data());
                const auto it = pending_document_receipts_.constFind(token);
                if (it == pending_document_receipts_.cend() || !store || store->attachmentSessionId() != it->session
                    || it->peer != peer || !it->connection
                    || sync_manager_->documentConnection(peer) != it->connection
                    || receipt.value("documentId").toString() != it->documentId
                    || receipt.value("contentHash").toString() != it->hash
                    || !receipt.value("accepted").isBool()) return;
                static const QStringList outcomes{"created", "updated", "current", "version", "deleted", "kept"};
                const auto outcome = receipt.value("outcome").toString();
                const bool received = receipt.value("accepted").toBool();
                finishDocumentReceipt(token, received, received
                    ? tr("Copy received") : tr("Copy rejected (receiver busy, copy differs, or validation/save failed; retry)"),
                    outcomes.contains(outcome) ? outcome : QString());
            });
    connect(sync_manager_.get(), &network::SyncManager::peerUnpaired,
            this, [this](const Uuid& device_id) {
                auto* store = qobject_cast<DataStore*>(data_store_.data());
                const auto deviceId = QString::fromStdString(device_id.to_string());
                if (!store) return;
                if (!store->isDevicePaired(deviceId)) {
                    // Not paired with it, so this is a refusal: the peer has this device blocked.
                    emit blockedByPeer(deviceId, device_name_in(discovered_peers_, deviceId));
                    return;
                }
                const auto deviceName = paired_device_name(store, deviceId);
                // Re-pairing remains possible after a peer unpairs us.
                store->removePairedDevice(deviceId);
                emit pairingRemovedByPeer(deviceId, deviceName);
            });

    const auto upsertDiscoveredPeer =
        [this](const QString& deviceId,
               const QString& deviceName,
               const QString& userName,
               const QString& host,
               int port) {
            if (deviceId.isEmpty()) return;
            clearDiscoveredPeerFailures(deviceId);

            QVariantMap device;
            device["deviceId"] = deviceId;
            device["deviceName"] = deviceName;
            device["userName"] = userName;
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
                noteDocumentPeersForAutomaticSync();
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
                if (incoming_document_transfer_ && incoming_document_transfer_->peer == device_id)
                    finishIncomingDocumentTransfer(false, tr("Incoming copy unconfirmed (device disconnected)"));
                const auto tokens = pending_document_receipts_.keys();
                for (const auto& token : tokens) {
                    if (pending_document_receipts_.contains(token) && pending_document_receipts_[token].peer == device_id)
                        finishDocumentReceipt(token, false, tr("Copy unconfirmed (device disconnected)"));
                }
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
                const auto generation = snapshot_session_generation_;
                emit peerDiscovered(
                    QString::fromStdString(peer.device_id.to_string()),
                    peer.device_name,
                    peer.host.toString(),
                    static_cast<int>(peer.port));
                if (snapshot_session_generation_ != generation) return;

                upsertDiscoveredPeer(
                    QString::fromStdString(peer.device_id.to_string()),
                    peer.device_name,
                    peer.user_name,
                    peer.host.toString(),
                    static_cast<int>(peer.port));
            });
    connect(sync_manager_.get(), &network::SyncManager::peerRekeyed,
            this, [this](const Uuid& placeholder_id, const Uuid& device_id) {
                // A share requested by host learns the device id from the Hello. When an older
                // connection to that device wins the dedupe, no peerHelloReceived follows, so
                // send over whichever connection is ready now.
                if (pending_direct_share_request_ && pending_direct_share_request_->by_host &&
                    pending_direct_share_request_->device_id == placeholder_id) {
                    pending_direct_share_request_->device_id = device_id;
                    pending_direct_share_request_->by_host = false;
                    if (sync_manager_->isPeerReadyForPairing(device_id)) {
                        sendPendingDirectShareRequest(device_id);
                    }
                }
                if (!pending_device_pairing_request_ || !pending_device_pairing_request_->by_host ||
                    pending_device_pairing_request_->device_id != placeholder_id) {
                    return;
                }
                pending_device_pairing_request_->device_id = device_id;
                const auto request = *pending_device_pairing_request_;
                const auto generation = snapshot_session_generation_;
                emit pairingHostResolved(request.host,
                                         request.port,
                                         QString::fromStdString(device_id.to_string()),
                                         sync_manager_->peerDeviceName(device_id));
                if (snapshot_session_generation_ != generation) return;
                sendPendingDevicePairingRequest(device_id);
            });
    connect(sync_manager_.get(), &network::SyncManager::peerHelloReceived,
            this, [this, upsertDiscoveredPeer](const Uuid& device_id,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                const auto generation = snapshot_session_generation_;
                upsertDiscoveredPeer(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    sync_manager_->peerUserName(device_id),
                    host,
                    static_cast<int>(port));
                if (snapshot_session_generation_ != generation) return;
                sendPendingDirectShareRequest(device_id);
                sendPendingDirectShareResponse(device_id);
                sendPendingDevicePairingRequest(device_id);
                emit peerHelloReceived(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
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
    connect(sync_manager_.get(), &network::SyncManager::peerLegacyNameObserved,
            this, [this](const Uuid& device_id, const QString& legacy_name) {
                auto& known = observed_legacy_names_[device_id];
                if (known == legacy_name) return;
                known = legacy_name;
                syncPeerLegacyNames();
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
    connect(sync_manager_.get(), &network::SyncManager::peerClientVersionIncompatible,
            this, [this](const Uuid& device_id,
                         const QString& remote_client_version,
                         const QString& local_client_version,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port) {
                emit peerClientVersionIncompatible(
                    QString::fromStdString(device_id.to_string()),
                    remote_client_version,
                    local_client_version,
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
                         uint16_t port,
                         const QString& user_name) {
                const auto generation = snapshot_session_generation_;
                upsertDiscoveredPeer(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    user_name,
                    host,
                    static_cast<int>(port));
                if (snapshot_session_generation_ != generation) return;
                emit peerApprovalRequired(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    host,
                    static_cast<int>(port),
                    user_name);
            });
    connect(sync_manager_.get(), &network::SyncManager::pairingRequestReceived,
            this, [this](const Uuid& device_id,
                         const QString& device_name,
                         const QString& host,
                         uint16_t port,
                         const QString& user_name) {
                emit pairingRequestReceived(
                    QString::fromStdString(device_id.to_string()),
                    device_name,
                    host,
                    static_cast<int>(port),
                    user_name);
            });
    connect(sync_manager_.get(), &network::SyncManager::pairingResponseReceived,
            this, [this](const Uuid& device_id,
                         bool accepted,
                         const QString& reason) {
                if (pending_device_pairing_request_ &&
                    pending_device_pairing_request_->device_id == device_id) {
                    const auto request = *std::exchange(pending_device_pairing_request_, std::nullopt);
                    const auto generation = snapshot_session_generation_;
                    if (accepted) rememberAcceptedPairing(request);
                    if (snapshot_session_generation_ != generation) return;
                }
                emit pairingResponseReceived(
                    QString::fromStdString(device_id.to_string()),
                    accepted,
                    reason);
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
    connect(sync_manager_.get(), &network::SyncManager::warning,
            this, &SyncController::warning);

    inbound_coordinator_ = new SyncInboundCoordinator(this);
    connect(inbound_coordinator_, &SyncInboundCoordinator::applyingIncomingSnapshotsChanged,
            this, &SyncController::applyingIncomingSnapshotsChanged);
    connect(inbound_coordinator_, &SyncInboundCoordinator::applyingIncomingSnapshotsChanged,
            this, &SyncController::notifySyncActivityIfChanged);
    connect(inbound_coordinator_, &SyncInboundCoordinator::incomingSnapshotsApplied,
            this, &SyncController::incomingSnapshotsApplied);
    connect(inbound_coordinator_, &SyncInboundCoordinator::incomingSnapshotsApplied,
            this, &SyncController::holdSyncActivity);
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
        const auto manifestMap = manifest_from_object(parsed);
        if (sync_snapshot_log_enabled()) {
            qInfo() << "SYNC: received peer manifest"
                    << "pages=" << manifestMap[QStringLiteral("pageManifest")].toList().size()
                    << "attachments=" << manifestMap[QStringLiteral("attachmentManifest")].toList().size();
        }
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
    const auto generation = snapshot_session_generation_;
    snapshot_parse_pool_.start([guard, generation, payload, receiveStartMs, peerIdString, peerNameTrimmed]() {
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
            [guard, generation, result = std::move(result), elapsedMs]() mutable {
                if (!guard || guard->snapshot_session_generation_ != generation) {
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
    const auto generation = snapshot_session_generation_;
    if (!result.valid) {
        if (!result.raw_payload.isEmpty()) {
            qWarning() << "SYNC: invalid PagesSnapshot JSON";
            emit pageSnapshotReceived(result.raw_payload);
            if (snapshot_session_generation_ != generation) return;
        } else {
            qWarning() << "SYNC: PagesSnapshot missing pages array";
        }
        finishInboundSyncActivity();
        return;
    }

    if (result.manifest_only) {
        if (outbound_coordinator_) {
            outbound_coordinator_->handlePeerManifestReceived(result.manifest);
            if (snapshot_session_generation_ != generation) return;
        }
        emit peerManifestReceived(result.manifest);
        if (snapshot_session_generation_ != generation) return;
        finishInboundSyncActivity();
        return;
    }

    emit pageSnapshotReceived(result.raw_payload);
    if (snapshot_session_generation_ != generation) return;
    network::write_sync_trace(QStringLiteral("snapshot_parse_done"), {
        {QStringLiteral("pages"), result.pages.size()},
        {QStringLiteral("attachments"), result.attachments.size()},
        {QStringLiteral("deletedPages"), result.deleted_pages.size()},
        {QStringLiteral("bytes"), result.raw_payload.toUtf8().size()},
    });

    if (!result.attachments.isEmpty()) {
        emit attachmentSnapshotReceivedAttachments(result.attachments);
        if (snapshot_session_generation_ != generation) return;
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
        if (snapshot_session_generation_ != generation) return;
        pagesToApply = enrichedPages;
    } else {
        emit pageSnapshotReceivedPages(result.pages);
        if (snapshot_session_generation_ != generation) return;
    }

    if (!result.blocks.isEmpty()) {
        emit blockSnapshotReceivedBlocks(result.blocks);
        if (snapshot_session_generation_ != generation) return;
    }

    if (!result.deleted_pages.isEmpty()) {
        emit deletedPageSnapshotReceivedPages(result.deleted_pages);
        if (snapshot_session_generation_ != generation) return;
    }

    if (!result.notebooks.isEmpty()) {
        emit notebookSnapshotReceivedNotebooks(result.notebooks);
        if (snapshot_session_generation_ != generation) return;
    }

    if (!result.deleted_notebooks.isEmpty()) {
        emit deletedNotebookSnapshotReceivedNotebooks(result.deleted_notebooks);
        if (snapshot_session_generation_ != generation) return;
    }

    // Local only, never sent: names the device in "N pages moved to Trash by <device>".
    QVariantList deletedPagesToApply = result.deleted_pages;
    if (!result.remote_device_name.isEmpty()) {
        for (auto& entry : deletedPagesToApply) {
            auto deleted = entry.toMap();
            deleted.insert(QStringLiteral("remoteDeviceName"), result.remote_device_name);
            entry = deleted;
        }
    }

    if (apply_incoming_enabled_ && inbound_coordinator_) {
        network::write_sync_trace(QStringLiteral("inbound_enqueue"), {
            {QStringLiteral("pages"), pagesToApply.size()},
            {QStringLiteral("attachments"), result.attachments.size()},
            {QStringLiteral("deletedPages"), result.deleted_pages.size()},
        });
        inbound_coordinator_->enqueueSnapshot(result.attachments,
                                             pagesToApply,
                                             deletedPagesToApply,
                                             result.notebooks,
                                             result.deleted_notebooks,
                                             result.blocks);
    }
    if (snapshot_session_generation_ != generation) return;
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
    resetSyncSessionState();
    const auto generation = ++datastore_binding_generation_;
    for (const auto& connection : datastore_connections_) QObject::disconnect(connection);
    datastore_connections_.clear();
    data_store_ = store;
    if (inbound_coordinator_) {
        inbound_coordinator_->setDataStore(store);
    }
    if (outbound_coordinator_) {
        outbound_coordinator_->setDataStore(store);
    }
    auto* typedStore = qobject_cast<DataStore*>(store);
    const auto refreshTrusted = [this, generation]() {
        if (datastore_binding_generation_ != generation) return;
        sync_manager_->setTrustedPeerIds(trusted_peer_ids_from_store(
            qobject_cast<DataStore*>(data_store_.data())));
        if (datastore_binding_generation_ != generation) return;
        syncPeerLegacyNames();
    };
    const auto refreshBlocked = [this, generation]() {
        if (datastore_binding_generation_ != generation) return;
        sync_manager_->setBlockedPeerIds(blocked_peer_ids_from_store(
            qobject_cast<DataStore*>(data_store_.data())));
    };
    refreshTrusted();
    refreshBlocked();
    if (typedStore) {
        datastore_connections_.append(connect(typedStore, &DataStore::pairedDevicesChanged,
                                             this, refreshTrusted));
        datastore_connections_.append(connect(typedStore, &DataStore::localDocumentsChanged,
            this, [this, generation]() {
                if (datastore_binding_generation_ == generation) scheduleAutomaticDocumentSync();
            }));
        datastore_connections_.append(connect(typedStore, &DataStore::unpairedDevicesChanged,
                                             this, refreshBlocked));
        datastore_connections_.append(connect(typedStore, &DataStore::currentUserNameChanged,
            this, [this, generation]() {
                if (datastore_binding_generation_ != generation) return;
                if (!configured_) return;
                const auto wasSyncing = sync_manager_->isSyncing();
                if (wasSyncing) stopSync();
                if (datastore_binding_generation_ != generation) return;
                configureInternal(workspace_name_, device_name_, false, true);
                if (datastore_binding_generation_ != generation) return;
                if (wasSyncing) startSync();
            }));
        datastore_connections_.append(connect(typedStore, &DataStore::pageContentPatchRejected,
            this, [this, generation](const QStringList&) {
                if (datastore_binding_generation_ != generation) return;
                if (outbound_coordinator_) outbound_coordinator_->handleContentPatchRejected();
            }));
        datastore_connections_.append(connect(typedStore, &DataStore::pagesAutoMerged,
            this, [this, generation](const QStringList&) {
                if (datastore_binding_generation_ != generation) return;
                if (outbound_coordinator_) outbound_coordinator_->notifyLocalContentChanged();
            }));
        datastore_connections_.append(connect(typedStore, &DataStore::pageConflictResolved,
            this, [this, generation](const QString&) {
                if (datastore_binding_generation_ != generation) return;
                if (outbound_coordinator_) outbound_coordinator_->notifyLocalContentChanged();
            }));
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

bool SyncController::syncEnabled() const {
    return sync_enabled_;
}

void SyncController::setSyncEnabled(bool enabled) {
    if (sync_enabled_ == enabled) return;
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    // Saved per workspace (sync.ini); controllers without a settings file keep it in memory.
    if (store && !store->syncSettingsPath().isEmpty()) {
        auto settings = sync_settings_for_store(data_store_);
        if (!persist_setting(*settings, kSettingsSyncEnabled, enabled)) {
            emit error(tr("Failed to save sync settings"));
            return;
        }
    }
    sync_enabled_ = enabled;
    if (!enabled) stopSync();
    else if (configured_ && !pairing_flow_active_) startSync();
    emit syncEnabledChanged();
}

void SyncController::setIdentitySettingsPath(const QString& path) {
    identity_settings_path_ = path.trimmed();
}

QString SyncController::identitySettingsPath() const {
    return identity_settings_path_;
}

std::unique_ptr<QSettings> SyncController::makeIdentitySettings() const {
    if (!identity_settings_path_.isEmpty()) {
        return std::make_unique<QSettings>(identity_settings_path_, QSettings::IniFormat);
    }
    return std::make_unique<QSettings>();
}

void SyncController::setBindAddress(const QHostAddress& address) {
    bind_address_ = address.isNull() ? QHostAddress::Any : address;
}

QHostAddress SyncController::bindAddress() const {
    return bind_address_;
}

void SyncController::setPreferredPort(std::optional<uint16_t> port) {
    preferred_port_ = port;
}

std::optional<uint16_t> SyncController::preferredPort() const {
    return preferred_port_;
}

void SyncController::setAllowPortFallback(bool allow) {
    allow_port_fallback_ = allow;
}

bool SyncController::allowPortFallback() const {
    return allow_port_fallback_;
}

void SyncController::setDiscoveryEnabled(bool enabled) {
    if (sync_manager_) {
        sync_manager_->setDiscoveryEnabled(enabled);
    }
}

bool SyncController::discoveryEnabled() const {
    return sync_manager_ ? sync_manager_->discoveryEnabled() : false;
}

void SyncController::setDiscoveryBackend(const QString& backend) {
    if (sync_manager_) {
        sync_manager_->setDiscoveryBackend(backend);
    }
}

void SyncController::setSyncEnabledInMemory(bool enabled) {
    if (sync_enabled_ == enabled) {
        return;
    }
    sync_enabled_ = enabled;
    if (!enabled && sync_manager_ && sync_manager_->isSyncing()) {
        stopSync();
    }
    emit syncEnabledChanged();
}

QString SyncController::localDeviceId() const {
    if (!sync_manager_ || sync_manager_->deviceId().is_nil()) {
        return {};
    }
    return QString::fromStdString(sync_manager_->deviceId().to_string());
}

QString SyncController::localPublicKeyFingerprint() const {
    return sync_manager_ ? sync_manager_->localPublicKeyFingerprint() : QString{};
}

QString SyncController::peerPublicKeyFingerprint(const QString& deviceId) const {
    const auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed || !sync_manager_) {
        return {};
    }
    return sync_manager_->peerPublicKeyFingerprint(*parsed);
}

QVariantList SyncController::connectedPeersInfo() const {
    QVariantList out;
    if (!sync_manager_) {
        return out;
    }
    auto* store = qobject_cast<DataStore*>(data_store_.data());
    const auto paired = store ? store->getPairedDevices() : QVariantList{};
    for (const auto& id : sync_manager_->connectedPeerIds()) {
        const auto idStr = QString::fromStdString(id.to_string());
        auto name = sync_manager_->peerDeviceName(id);
        if (name.isEmpty()) {
            name = paired_device_name(store, idStr);
        }
        auto host = sync_manager_->peerHost(id);
        auto port = static_cast<int>(sync_manager_->peerPort(id));
        if (host.isEmpty() || port <= 0) {
            for (const auto& entry : paired) {
                const auto map = entry.toMap();
                if (map.value(QStringLiteral("deviceId")).toString() == idStr) {
                    if (host.isEmpty()) host = map.value(QStringLiteral("host")).toString();
                    if (port <= 0) port = map.value(QStringLiteral("port")).toInt();
                    break;
                }
            }
        }
        out.append(QVariantMap{
            {QStringLiteral("deviceId"), idStr},
            {QStringLiteral("deviceName"), name},
            {QStringLiteral("host"), host},
            {QStringLiteral("port"), port},
            {QStringLiteral("publicKeyFingerprint"), sync_manager_->peerPublicKeyFingerprint(id)},
        });
    }
    return out;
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
    if (enabled) scheduleAutomaticDocumentSync();
    else document_auto_sync_timer_.stop();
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

QString SyncController::legacyWorkspaceName() const {
    return workspace_name_;
}

// Stored names plus the names seen this session (which win) go to SyncManager for the Hello
// echo; seen names that differ from a paired device's stored one are written back.
void SyncController::syncPeerLegacyNames() {
    auto* store = qobject_cast<DataStore*>(data_store_.data());
    const auto stored = peer_legacy_names_from_store(store);
    auto merged = stored;
    for (const auto& [id, name] : observed_legacy_names_) merged[id] = name;
    sync_manager_->setPeerLegacyNames(merged);
    if (!store) return;
    const auto paired = trusted_peer_ids_from_store(store);
    for (const auto& [id, name] : observed_legacy_names_) {
        const auto it = stored.find(id);
        if (paired.count(id) == 0 || (it != stored.end() && it->second == name)) continue;
        // Emits pairedDevicesChanged, which calls back here; the names then match.
        store->setPairedDeviceLegacyName(QString::fromStdString(id.to_string()), name);
    }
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

bool SyncController::configureInternal(const QString& legacyWorkspaceName,
                                       const QString& deviceName,
                                       bool persist_settings,
                                       bool use_persisted_device_id) {
    const auto resolvedWorkspaceName = network::is_valid_legacy_workspace_name(legacyWorkspaceName)
        ? legacyWorkspaceName.trimmed()
        : network::generate_legacy_workspace_name();
    
    const QString resolved_name = deviceName.isEmpty()
        ? QStringLiteral("This Device") // i18n-ignore: advertised to peers
        : deviceName.trimmed();
    auto settings = makeIdentitySettings();
    Uuid device_id = Uuid::generate();
    if (use_persisted_device_id) {
        const auto key = device_id_key_for_store(data_store_);
        const auto* ds = qobject_cast<DataStore*>(data_store_);
        const auto storage_id = ds ? ds->workspaceStorageId() : QString{};
        const auto resolution = resolveDeviceId(*settings, key);
        device_id = resolution.id;
        qInfo().noquote() << "SYNC: device identity" // i18n-ignore: log text
                          << "source=" + deviceIdSourceName(resolution.source)
                          << "id=" + QString::fromStdString(device_id.to_string())
                          << "key=" + key
                          << "storageId=" + (storage_id.isEmpty() ? QStringLiteral("none") : storage_id)
                          << "settings=" + settings->fileName()
                          << QString("persisted=%1").arg(resolution.persisted ? "yes" : "no");
        if (resolution.source == DeviceIdResolution::Source::GeneratedInvalid) {
            qInfo().noquote() << "SYNC: device identity previous invalid value=" // i18n-ignore: log text
                              << resolution.invalidStoredValue.left(64);
        }
        if (resolution.source != DeviceIdResolution::Source::Loaded && !resolution.persisted) {
            emit warning(tr("Could not save this device's sync identity. Paired devices may not recognize it after a restart."));
        }
    }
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
    if (persist_settings) {
        auto syncSettings = sync_settings_for_store(data_store_);
        syncSettings->remove(QStringLiteral("sync/workspace_id"));
        syncSettings->setValue(QString::fromLatin1(kSettingsWorkspaceName), resolvedWorkspaceName);
        syncSettings->setValue(QString::fromLatin1(kSettingsDeviceName), resolved_name);
        syncSettings->sync();
        if (syncSettings->status() != QSettings::NoError) {
            emit error(tr("Failed to save sync configuration"));
            return false;
        }
    }
    const auto previousWorkspaceName = workspace_name_;
    workspace_name_ = resolvedWorkspaceName;
    device_name_ = resolved_name;
    if (previousWorkspaceName != workspace_name_ && qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC")) {
        qInfo() << "SYNC: legacy workspace name"
                << "from=" << previousWorkspaceName
                << "to=" << workspace_name_;
    }
    if (!persist_settings && qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC")) {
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
    emit deviceNameChanged();
    remote_presences_.clear();
    if (outbound_coordinator_) {
        outbound_coordinator_->setRemoteAutoSyncEnabled(false);
    }
    emit remotePresenceChanged();
    return true;
}

bool SyncController::configure(const QString& legacyWorkspaceName, const QString& deviceName) {
    return configureInternal(legacyWorkspaceName, deviceName, true, true);
}

bool SyncController::configureTransient(const QString& legacyWorkspaceName, const QString& deviceName) {
    return configureInternal(legacyWorkspaceName, deviceName, false, true);
}

bool SyncController::configureTransientEphemeral(const QString& legacyWorkspaceName, const QString& deviceName) {
    return configureInternal(legacyWorkspaceName, deviceName, false, false);
}

bool SyncController::saveIdentity(const QString& deviceName) {
    const auto resolvedDeviceName = deviceName.trimmed().isEmpty()
        ? QStringLiteral("This Device") // i18n-ignore: advertised to peers
        : deviceName.trimmed();

    const auto wasSyncing = sync_manager_->isSyncing();
    const auto deviceChanged = device_name_ != resolvedDeviceName;

    qInfo() << "SYNC: saveIdentity"
            << "device_changed=" << deviceChanged
            << "was_syncing=" << wasSyncing
            << "device=" << resolvedDeviceName;

    if (wasSyncing && deviceChanged) {
        stopSync();
    }

    // Keeps the legacy name; configureInternal generates one if this device has none yet.
    if (!configureInternal(workspace_name_, resolvedDeviceName, true, true)) {
        if (wasSyncing) startSync();
        return false;
    }

    if (wasSyncing && !startSync()) {
        return false;
    }

    return true;
}

void SyncController::setDeviceName(const QString& deviceName) {
    const auto trimmed = deviceName.trimmed().isEmpty()
        ? QStringLiteral("This Device") // i18n-ignore: advertised to peers
        : deviceName.trimmed();
    if (device_name_ == trimmed) {
        return;
    }

    auto settings = sync_settings_for_store(data_store_);
    if (!persist_setting(*settings, kSettingsDeviceName, trimmed)) {
        emit error(tr("Failed to save sync device name"));
        return;
    }
    device_name_ = trimmed;
    emit deviceNameChanged();
}

bool SyncController::tryAutoStart(const QString& defaultDeviceName) {
    auto settings = sync_settings_for_store(data_store_);
    const auto* syncStore = qobject_cast<DataStore*>(data_store_.data());
    if (syncStore && !syncStore->syncSettingsPath().isEmpty()) {
        const auto saved = settings->value(QString::fromLatin1(kSettingsSyncEnabled), true).toBool();
        if (saved != sync_enabled_) {
            sync_enabled_ = saved;
            emit syncEnabledChanged();
        }
    }
    const auto storedName = settings->value(QString::fromLatin1(kSettingsWorkspaceName)).toString();
    const auto legacyName = network::is_valid_legacy_workspace_name(storedName)
        ? storedName.trimmed()
        : network::initial_legacy_workspace_name(paired_legacy_names(
              qobject_cast<DataStore*>(data_store_.data())));
    const auto deviceName = settings->value(QString::fromLatin1(kSettingsDeviceName), defaultDeviceName).toString();
    if (!configure(legacyName, deviceName)) {
        return false;
    }
    return startSync();
}

bool SyncController::startSync() {
    if (!sync_enabled_) return false;
    if (!configured_) {
        emit error(tr("Sync not configured"));
        return false;
    }
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    sync_manager_->setDocumentTransferEnabled(store && store->isReady() && store->workspaceMode());
    sync_manager_->setDocumentReceiptsEnabled(true);
    sync_manager_->setDocumentOffersEnabled(true);
    sync_manager_->setDocumentChunksEnabled(true);
    sync_manager_->setDocumentTombstonesEnabled(true);
    const auto started = sync_manager_->start(
        preferred_port_.value_or(network::preferred_sync_port()),
        bind_address_,
        allow_port_fallback_);
    if (outbound_coordinator_) {
        outbound_coordinator_->setSyncing(sync_manager_->isSyncing());
        outbound_coordinator_->setPeerCount(sync_manager_->connectedPeerCount());
    }
    return started;
}

void SyncController::stopSync() {
    sync_manager_->stop();
    resetSyncSessionState();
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

void SyncController::shutdownWorkspaceSession() {
    stopSync();
    pending_device_pairing_request_.reset();
    pending_direct_share_request_.reset();
    pending_direct_share_response_.reset();
    setPairingFlowActive(false);
    setDataStore(nullptr);
    sync_manager_->setTrustedPeerIds({});
    sync_manager_->setBlockedPeerIds({});
    discovered_peers_.clear();
    discovered_peer_failure_counts_.clear();
    configured_ = false;
    workspace_name_.clear();
    device_name_.clear();
    observed_legacy_names_.clear();
    if (outbound_coordinator_) {
        outbound_coordinator_->setWorkspaceId({});
        outbound_coordinator_->resetSessionState();
    }
    emit discoveredPeersChanged();
    emit configuredChanged();
    emit deviceNameChanged();
}

void SyncController::connectToPeer(const QString& deviceId,
                                   const QString& host,
                                   int port) {
    auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed) {
        emit error(tr("Invalid peer ID"));
        return;
    }

    auto settings = makeIdentitySettings();
    const auto stored = settings->value(device_id_key_for_store(data_store_)).toString();
    if (!stored.isEmpty()) {
        auto parsedLocal = Uuid::parse(stored.toStdString());
        if (parsedLocal && *parsedLocal == *parsed) {
            return;
        }
    }

    if (port <= 0 || port > 65535) {
        emit error(tr("Invalid peer port"));
        return;
    }
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty()) {
        emit error(tr("Invalid peer host"));
        return;
    }
    if (sync_snapshot_log_enabled()) {
        qInfo() << "SYNC: connectToPeer deviceId=" << deviceId << "host=" << trimmedHost << "port=" << port;
    }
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
        emit error(tr("Invalid share device endpoint"));
        return {};
    }
    if (trimmedUserName.isEmpty()) {
        emit error(tr("Set a username before adding a share contact"));
        return {};
    }
    if (!sync_manager_->isSyncing()) {
        emit error(tr("Sync must be running to connect to share contacts"));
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

QString SyncController::requestDirectShareByHost(const QString& host,
                                                 int port,
                                                 const QString& userName) {
    const auto trimmedHost = host.trimmed();
    const auto trimmedUserName = userName.trimmed();
    if (trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        emit error(tr("Invalid share device endpoint"));
        return {};
    }
    if (trimmedUserName.isEmpty()) {
        emit error(tr("Set a username before adding a share contact"));
        return {};
    }
    if (!sync_manager_->isSyncing()) {
        emit error(tr("Sync must be running to connect to share contacts"));
        return {};
    }

    // Like requestDevicePairingByHost: connect under a placeholder id that the Hello replaces.
    const auto placeholder = Uuid::generate();
    const auto channelId = QString::fromStdString(Uuid::generate().to_string());
    pending_direct_share_request_ = PendingDirectShareRequest{
        placeholder, channelId, trimmedUserName, false, true};
    sync_manager_->connectToEndpoint(
        placeholder, trimmedHost, static_cast<uint16_t>(port), true, true);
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
        emit error(tr("Invalid direct share request"));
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
        emit error(tr("Invalid shared user endpoint"));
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
    connectToHostWithPort(host, network::kDefaultSyncPort);
}

void SyncController::connectToHostWithPort(const QString& host, int port) {
    if (port <= 0 || port > 65535) {
        emit error(tr("Invalid peer port"));
        return;
    }
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty()) {
        emit error(tr("Invalid peer host"));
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
        emit error(tr("Invalid device endpoint"));
        return false;
    }
    if (!sync_manager_->isSyncing()) {
        emit error(tr("Sync must be configured before pairing a device"));
        return false;
    }

    // Asking to pair is an explicit choice to trust the device again, so lift any block first;
    // otherwise this side would refuse the device's Hello and the request could never arrive.
    if (auto* store = qobject_cast<DataStore*>(data_store_.data()); store && store->isDeviceUnpaired(deviceId)) {
        store->removeUnpairedDevice(deviceId);
    }

    pending_device_pairing_request_ = PendingDevicePairingRequest{*parsed, false, trimmedHost, port};
    sync_manager_->connectToEndpoint(
        *parsed, trimmedHost, static_cast<uint16_t>(port), false, true);
    sendPendingDevicePairingRequest(*parsed);
    return true;
}

bool SyncController::requestDevicePairingByHost(const QString& host, int port) {
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        emit error(tr("Invalid device endpoint"));
        return false;
    }
    if (!sync_manager_->isSyncing()) {
        emit error(tr("Sync must be configured before pairing a device"));
        return false;
    }

    const auto placeholder = Uuid::generate();
    pending_device_pairing_request_ = PendingDevicePairingRequest{placeholder, false, trimmedHost, port, true};
    sync_manager_->connectToEndpoint(
        placeholder, trimmedHost, static_cast<uint16_t>(port), true, true);
    return true;
}

void SyncController::sendPendingDevicePairingRequest(const Uuid& deviceId) {
    if (!pending_device_pairing_request_ ||
        pending_device_pairing_request_->device_id != deviceId ||
        pending_device_pairing_request_->sent ||
        !sync_manager_->isPeerReadyForPairing(deviceId)) {
        return;
    }
    sync_manager_->sendPairingRequest(deviceId);
    pending_device_pairing_request_->sent = true;
}

// The device this side asked to pair with is trusted as soon as it accepts, so its next
// connection syncs at once instead of waiting on an approval prompt (and dropping its manifest).
void SyncController::rememberAcceptedPairing(const PendingDevicePairingRequest& request) {
    auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (!store) return;
    const auto deviceId = QString::fromStdString(request.device_id.to_string());
    const auto announcedName = sync_manager_->peerDeviceName(request.device_id);
    const auto name = announcedName.isEmpty()
        ? QStringLiteral("Paired device") // i18n-ignore: stored device name, matches the QML fallback
        : announcedName;
    const auto session = store->attachmentSessionId();
    store->savePairedDevice(deviceId, name, sync_manager_->peerLegacyName(request.device_id));
    if (store->attachmentSessionId() != session || request.host.isEmpty() || request.port <= 0) return;
    // A typed network name stays preferred over the addresses later Hellos report.
    if (request.by_host) {
        store->setPairedDevicePreferredEndpoint(deviceId, request.host, request.port);
    } else {
        store->updatePairedDeviceEndpoint(deviceId, request.host, request.port);
    }
}

void SyncController::sendPairingResponse(const QString& deviceId,
                                        bool accepted,
                                        const QString& reason) {
    auto parsedPeer = Uuid::parse(deviceId.toStdString());
    if (!parsedPeer) {
        emit error(tr("Invalid pairing response parameters"));
        return;
    }
    sync_manager_->sendPairingResponse(*parsedPeer, accepted, reason);
}

void SyncController::approvePeer(const QString& deviceId, bool approved) {
    auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed) {
        emit error(tr("Invalid peer ID"));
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
        store->blockAndRemovePairedDevice(trimmed, deviceName, lastHost);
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

QString SyncController::peerUserName(const QString& deviceId) const {
    if (!sync_manager_) {
        return {};
    }
    const auto parsed = Uuid::parse(deviceId.toStdString());
    if (!parsed) {
        return {};
    }
    return sync_manager_->peerUserName(*parsed);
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
    ++snapshot_session_generation_;
    document_batch_.reset();
    if (incoming_document_transfer_) {
        delete incoming_document_transfer_->timer;
        incoming_document_transfer_.reset();
    }
    const auto transfers = pending_document_receipts_;
    pending_document_receipts_.clear();
    for (const auto& transfer : transfers) delete transfer.timer;
    emit documentTransferBusyChanged();
    snapshot_parse_pool_.clear();
    pending_snapshot_parses_ = 0;
    sync_activity_hold_timer_.stop();
    sync_activity_hold_ = false;
    if (inbound_coordinator_) {
        inbound_coordinator_->resetPendingIncomingSnapshots();
    }
    notifySyncActivityIfChanged();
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

int SyncController::sendWorkspaceDocument(const QString& documentId, bool keepBoth) {
    if (documentTransferBusy()) return 0;
    return sendDocumentCopy(documentId, keepBoth);
}

int SyncController::sendDocumentCopy(const QString& documentId, bool keepBoth) {
    const QPointer<DataStore> store = qobject_cast<DataStore*>(data_store_.data());
    if (!store || pairing_flow_active_) return 0;
    const auto previous = pending_document_receipts_.keys();
    for (const auto& token : previous) {
        if (pending_document_receipts_[token].documentId != documentId) continue;
        delete pending_document_receipts_.take(token).timer;
    }
    const auto targets = document_batch_ ? document_batch_->targets : sync_manager_->documentPeerIds();
    if (targets.empty()) {
        emit error(tr("Connect an approved device with document-copy support before sending files."));
        return 0;
    }
    const bool allowLarge = std::any_of(targets.begin(), targets.end(), [this](const Uuid& peer) {
        return sync_manager_->peerSupportsDocumentChunks(peer);
    });
    const auto generation = snapshot_session_generation_;
    const auto session = store->attachmentSessionId();
    auto payload = store->documentPayload(documentId, allowLarge);
    if (keepBoth && !payload.isEmpty()) {
        auto version = QJsonDocument::fromJson(payload).object();
        version["keepBoth"] = true;
        payload = QJsonDocument(version).toJson(QJsonDocument::Compact);
    }
    if (payload.isEmpty() || snapshot_session_generation_ != generation
        || !store || store->attachmentSessionId() != session) return 0;
    const auto document = QJsonDocument::fromJson(payload).object();
    const bool tombstone = document.value("deleted").toBool();
    int byteCount = 0;
    for (const auto& value : document.value("entries").toArray()) {
        const auto bytes = value.toObject().value("bytes").toString();
        byteCount += bytes.size() / 4 * 3 - (bytes.endsWith("==") ? 2 : bytes.endsWith('=') ? 1 : 0);
    }
    const bool chunked = byteCount > 256 * 1024 || payload.size() > network::SyncManager::MAX_DOCUMENT_PAYLOAD_BYTES;
    int sent = 0;
    for (const auto& id : targets) {
        if (snapshot_session_generation_ != generation) break;
        if (chunked && !sync_manager_->peerSupportsDocumentChunks(id)) continue;
        if (tombstone && !sync_manager_->peerSupportsDocumentTombstones(id)) continue;
        auto copy = document;
        const bool receipts = sync_manager_->peerSupportsDocumentReceipts(id);
        const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (receipts) copy["transferId"] = token;
        const auto bytes = chunked ? payload : receipts ? QJsonDocument(copy).toJson(QJsonDocument::Compact) : payload;
        const QPointer<network::Connection> connection = sync_manager_->documentConnection(id);
        const QJsonObject begin{{"kind", "begin"}, {"transferId", token}, {"documentId", documentId},
            {"contentHash", document.value("contentHash")}, {"total", int(payload.size())},
            {"payloadHash", QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex())}};
        QJsonObject offer{{"kind", "offer"}, {"transferId", token}, {"documentId", documentId},
            {"name", document.value("name")}, {"contentHash", document.value("contentHash")}};
        if (document.contains("versionOf")) {
            offer["versionOf"] = document.value("versionOf");
            offer["versionHash"] = document.value("versionHash");
        }
        // Placement rides on the offer so a move alone does not resend content. An offer too large
        // for the offer channel falls back to the payload, which also carries placement.
        if (document.value("placement").isObject()) offer["placement"] = document.value("placement");
        const bool offering = document_batch_ && !tombstone && sync_manager_->peerSupportsDocumentOffers(id)
            && QJsonDocument(offer).toJson(QJsonDocument::Compact).size() <= 1024;
        const bool queued = offering
            ? sync_manager_->sendDocumentOffer(id, QJsonDocument(offer).toJson(QJsonDocument::Compact))
            : chunked ? sync_manager_->sendDocumentChunk(id, QJsonDocument(begin).toJson(QJsonDocument::Compact))
            : sync_manager_->sendDocumentPayload(id, bytes);
        if (document_batch_ && !offering) document_batch_->activeSent = true;
        if (!queued) continue;
        if (snapshot_session_generation_ != generation || !connection
            || sync_manager_->documentConnection(id) != connection) break;
        ++sent;
        if (!receipts) continue;
        auto* timer = new QTimer(this);
        timer->setSingleShot(true);
        pending_document_receipts_.insert(token, {id, documentId, document.value("contentHash").toString(),
            session, connection, timer, (chunked || offering) ? bytes : QByteArray{}, 0, chunked, offering});
        connect(timer, &QTimer::timeout, this, [this, token] {
            finishDocumentReceipt(token, false, tr("Copy unconfirmed (no receipt; retry)"));
        });
        timer->start(15000);
    }
    emit documentTransferBusyChanged();
    if (chunked && sent < int(targets.size()))
        emit error(tr("Larger copy was not queued for every device. Check connection and larger-copy support."));
    if (tombstone && sent < int(targets.size()))
        emit error(tr("Deletion was not sent to every device; update Zinc on devices without deletion support."));
    return sent;
}

bool SyncController::sendAllWorkspaceVersions() {
    return startDocumentBatch(false);
}

void SyncController::scheduleAutomaticDocumentSync() {
    if (!local_auto_sync_enabled_) return;
    // Jitter keeps two devices that connect together from starting batches in lockstep.
    document_auto_sync_timer_.start(1000 + QRandomGenerator::global()->bounded(1000));
}

// Schedule a sync when a document-capable peer becomes ready, so it receives files it missed.
void SyncController::noteDocumentPeersForAutomaticSync() {
    QSet<QString> current;
    for (const auto& peer : sync_manager_->documentPeerIds()) current.insert(QString::fromStdString(peer.to_string()));
    const bool added = !(current - document_auto_sync_peers_).isEmpty();
    document_auto_sync_peers_ = current;
    if (added) scheduleAutomaticDocumentSync();
}

void SyncController::runAutomaticDocumentSync() {
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (!store || !local_auto_sync_enabled_) return;
    if (store->documentImportBusy() || pairing_flow_active_ || documentTransferBusy()
        || !pending_document_receipts_.isEmpty()) {
        document_auto_sync_pending_ = true;
        if (!documentTransferBusy()) scheduleAutomaticDocumentSync();
        return;
    }
    startDocumentBatch(true);
}

bool SyncController::startDocumentBatch(bool automatic) {
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (!store || store->documentImportBusy() || pairing_flow_active_ || documentTransferBusy()
        || !pending_document_receipts_.isEmpty()) return false;
    const auto targets = sync_manager_->documentPeerIds();
    if (targets.empty() || !std::all_of(targets.begin(), targets.end(), [this](const Uuid& peer) {
        return sync_manager_->peerSupportsDocumentReceipts(peer);
    })) {
        if (!automatic)
            emit error(tr("Syncing files requires connected approved devices with receipt support."));
        return false;
    }
    DocumentBatch batch;
    batch.automatic = automatic;
    batch.token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    batch.session = store->attachmentSessionId();
    batch.targets = targets;
    for (const auto& value : store->workspaceDocuments()) {
        const auto document = value.toMap();
        const auto id = document.value("documentId").toString();
        batch.remaining.append(id);
        batch.names.insert(id, document.value("name").toString());
    }
    for (const auto& id : store->workspaceTombstoneIds()) {
        batch.remaining.append(id);
        batch.names.insert(id, "deleted document");
    }
    if (batch.remaining.isEmpty()) return false;
    batch.total = batch.remaining.size();
    document_batch_ = std::move(batch);
    scheduleDocumentBatch();
    emit documentTransferBusyChanged();
    return true;
}

void SyncController::scheduleDocumentBatch() {
    if (!document_batch_) return;
    const auto token = document_batch_->token;
    QTimer::singleShot(0, this, [this, token] {
        if (document_batch_ && document_batch_->token == token) advanceDocumentBatch();
    });
}

void SyncController::advanceDocumentBatch() {
    if (!document_batch_ || !pending_document_receipts_.isEmpty()) return;
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (!store || store->attachmentSessionId() != document_batch_->session) return;
    if (!document_batch_->active.isEmpty()) {
        ++document_batch_->completed;
        if (document_batch_->activeFailed) {
            ++document_batch_->failed;
            document_batch_->failures.append(document_batch_->names.value(document_batch_->active));
        }
        if (!document_batch_->activeFailed && !document_batch_->activeSent) ++document_batch_->unchanged;
        document_batch_->active.clear();
    }
    if (document_batch_->remaining.isEmpty()) {
        const auto batch = std::move(*document_batch_);
        document_batch_.reset();
        constexpr int automaticRetryLimit = 3;
        const bool retry = batch.automatic && batch.failed > 0 && document_auto_sync_retries_ < automaticRetryLimit;
        if (batch.automatic) document_auto_sync_retries_ = retry ? document_auto_sync_retries_ + 1 : 0;
        if (retry && local_auto_sync_enabled_)
            document_auto_sync_timer_.start((2000 << document_auto_sync_retries_) + QRandomGenerator::global()->bounded(1000));
        else if (!batch.automatic || batch.failed > 0 || batch.unchanged < batch.total)
            emit documentBatchStatus(tr("Changes finished · %1/%2 confirmed · %3 need attention · %4 already current")
                .arg(batch.completed - batch.failed).arg(batch.total).arg(batch.failed).arg(batch.unchanged)
                + (batch.failures.isEmpty() ? QString{} : " · " + batch.failures.join(", ")));
        emit documentTransferBusyChanged();
        return;
    }
    document_batch_->active = document_batch_->remaining.takeFirst();
    document_batch_->activeFailed = false;
    document_batch_->activeSent = false;
    const auto token = document_batch_->token;
    const auto id = document_batch_->active;
    if (!document_batch_->automatic)
        emit documentBatchStatus(tr("Sending changes · %1/%2 · %3 need attention")
            .arg(document_batch_->completed + 1).arg(document_batch_->total).arg(document_batch_->failed));
    if (!document_batch_ || document_batch_->token != token) return;
    const auto sent = sendDocumentCopy(id, true);
    if (!document_batch_ || document_batch_->token != token) return;
    if (sent != int(document_batch_->targets.size())) document_batch_->activeFailed = true;
    scheduleDocumentBatch();
}

bool SyncController::documentTransferCancelable() const {
    if (incoming_document_transfer_ || (document_batch_ && !document_batch_->automatic)) return true;
    return std::any_of(pending_document_receipts_.cbegin(), pending_document_receipts_.cend(),
        [](const auto& transfer) { return transfer.chunked && !transfer.payload.isEmpty(); });
}

bool SyncController::documentTransferBusy() const {
    if (document_batch_ || incoming_document_transfer_) return true;
    return std::any_of(pending_document_receipts_.cbegin(), pending_document_receipts_.cend(),
        [](const auto& transfer) { return !transfer.payload.isEmpty(); });
}

void SyncController::cancelDocumentTransfers() {
    document_auto_sync_timer_.stop();
    document_auto_sync_pending_ = false;
    const bool batchCancelled = document_batch_.has_value();
    document_batch_.reset();
    if (incoming_document_transfer_) finishIncomingDocumentTransfer(false, tr("Incoming copy cancelled"));
    const auto tokens = pending_document_receipts_.keys();
    for (const auto& token : tokens) finishDocumentReceipt(token, false, tr("Copy cancelled (delivery unconfirmed)"));
    if (batchCancelled) {
        emit documentBatchStatus(tr("Changes cancelled · delivery of queued copies unconfirmed"));
        emit documentTransferBusyChanged();
    }
}

void SyncController::finishDocumentReceipt(const QString& transferId, bool received, const QString& status, const QString& detail) {
    const auto it = pending_document_receipts_.find(transferId);
    if (it == pending_document_receipts_.end()) return;
    const auto transfer = it.value();
    pending_document_receipts_.erase(it);
    if (document_batch_ && document_batch_->active == transfer.documentId) {
        if (!received) document_batch_->activeFailed = true;
        scheduleDocumentBatch();
    }
    delete transfer.timer;
    if (transfer.chunked && !transfer.offering && !received && transfer.connection
        && sync_manager_->documentConnection(transfer.peer) == transfer.connection) {
        const QJsonObject cancel{{"kind", "cancel"}, {"transferId", transferId}};
        sync_manager_->sendDocumentChunk(transfer.peer, QJsonDocument(cancel).toJson(QJsonDocument::Compact));
    }
    emit documentTransferBusyChanged();
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (!store || store->attachmentSessionId() != transfer.session) return;
    const auto device = QString::fromStdString(transfer.peer.to_string());
    emit documentCopyStatus(transfer.documentId, detail.isEmpty()
        ? tr("%1 · device %2").arg(status, device)
        : tr("%1 · %2 · device %3").arg(status, documentOutcomeLabel(detail), device), QStringLiteral("outgoing"));
}

void SyncController::finishIncomingDocumentTransfer(bool accepted, const QString& status, const QString& documentOutcome) {
    if (!incoming_document_transfer_) return;
    const auto transfer = std::move(*incoming_document_transfer_);
    incoming_document_transfer_.reset();
    delete transfer.timer;
    const auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (store && store->attachmentSessionId() == transfer.session) {
        if (transfer.connection && sync_manager_->documentConnection(transfer.peer) == transfer.connection) {
            const QJsonObject receipt{{"transferId", transfer.token}, {"documentId", transfer.documentId},
                {"contentHash", transfer.hash}, {"accepted", accepted}, {"outcome", documentOutcome}};
            sync_manager_->sendDocumentReceipt(transfer.peer, QJsonDocument(receipt).toJson(QJsonDocument::Compact));
        }
        emit documentCopyStatus(transfer.documentId, status, QStringLiteral("incoming"));
    }
    emit documentTransferBusyChanged();
}

bool SyncController::sendOfferedDocument(const QString& token) {
    const auto it = pending_document_receipts_.find(token);
    if (it == pending_document_receipts_.end()) return false;
    it->offering = false;
    it->timer->start(15000);
    if (document_batch_) document_batch_->activeSent = true;
    if (!it->chunked) return sync_manager_->sendDocumentPayload(it->peer, it->payload);
    const QJsonObject begin{{"kind", "begin"}, {"transferId", token}, {"documentId", it->documentId},
        {"contentHash", it->hash}, {"total", int(it->payload.size())},
        {"payloadHash", QString::fromLatin1(QCryptographicHash::hash(it->payload, QCryptographicHash::Sha256).toHex())}};
    return sync_manager_->sendDocumentChunk(it->peer, QJsonDocument(begin).toJson(QJsonDocument::Compact));
}

void SyncController::handleDocumentOffer(const Uuid& peer, const QByteArray& payload) {
    const auto packet = QJsonDocument::fromJson(payload).object();
    const auto token = packet.value("transferId").toString();
    const auto id = packet.value("documentId").toString();
    const auto hash = packet.value("contentHash").toString();
    const QPointer<DataStore> store = qobject_cast<DataStore*>(data_store_.data());
    if (!store || QUuid(token).isNull() || QUuid(token).toString(QUuid::WithoutBraces) != token
        || QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id || hash.size() != 64) return;
    if (packet.value("kind").toString() == "offer") {
        const auto name = packet.value("name").toString();
        if (name.isEmpty() || name.size() > 255) return;
        const auto session = store->attachmentSessionId();
        const QPointer<network::Connection> connection = sync_manager_->documentConnection(peer);
        const bool have = !documentTransferBusy() && store->documentMatches(id, name, hash,
            packet.value("versionOf").toString(), packet.value("versionHash").toString());
        if (!store || store->attachmentSessionId() != session || !connection
            || sync_manager_->documentConnection(peer) != connection) return;
        if (have && packet.value("placement").isObject()) {
            store->applyDocumentPlacement(id, packet.value("placement").toObject());
            if (!store || store->attachmentSessionId() != session || sync_manager_->documentConnection(peer) != connection) return;
        }
        const QJsonObject result{{"kind", "result"}, {"transferId", token}, {"documentId", id},
            {"contentHash", hash}, {"have", have}};
        sync_manager_->sendDocumentOffer(peer, QJsonDocument(result).toJson(QJsonDocument::Compact));
        return;
    }
    const auto it = pending_document_receipts_.constFind(token);
    if (packet.value("kind").toString() != "result" || !packet.value("have").isBool()
        || it == pending_document_receipts_.cend() || !it->offering || it->peer != peer
        || it->documentId != id || it->hash != hash || it->session != store->attachmentSessionId()
        || !it->connection || sync_manager_->documentConnection(peer) != it->connection) return;
    if (packet.value("have").toBool()) finishDocumentReceipt(token, true, tr("Copy received"), "current");
    else if (!sendOfferedDocument(token)) finishDocumentReceipt(token, false, tr("Copy unconfirmed (send failed; retry)"));
}

void SyncController::handleDocumentChunk(const Uuid& peer, const QByteArray& payload) {
    const auto packet = QJsonDocument::fromJson(payload).object();
    const auto token = packet.value("transferId").toString();
    const auto kind = packet.value("kind").toString();
    auto* store = qobject_cast<DataStore*>(data_store_.data());
    if (!store) return;
    if (kind == "next") {
        auto it = pending_document_receipts_.find(token);
        if (it == pending_document_receipts_.end() || it->peer != peer || !it->chunked || it->offering
            || it->session != store->attachmentSessionId() || !it->connection
            || it->connection != sync_manager_->documentConnection(peer)) return;
        const auto offset = packet.value("offset");
        if (!offset.isDouble() || offset.toDouble(-1) != it->offset || it->offset >= it->payload.size()) return;
        const auto bytes = it->payload.mid(it->offset, network::SyncManager::DOCUMENT_CHUNK_BYTES);
        const QJsonObject chunk{{"kind", "data"}, {"transferId", token}, {"offset", it->offset},
            {"bytes", QString::fromLatin1(bytes.toBase64())}};
        it->offset += bytes.size();
        it->timer->start(15000);
        const auto documentId = it->documentId;
        const int percent = it->offset * 100 / it->payload.size();
        emit documentCopyStatus(documentId, tr("Sending copy · %1%").arg(percent), QStringLiteral("outgoing"));
        // Progress handlers may cancel or switch workspaces before the next packet is queued.
        it = pending_document_receipts_.find(token);
        if (it == pending_document_receipts_.end() || !it->connection
            || it->connection != sync_manager_->documentConnection(peer)) return;
        if (!sync_manager_->sendDocumentChunk(peer, QJsonDocument(chunk).toJson(QJsonDocument::Compact)))
            finishDocumentReceipt(token, false, tr("Copy unconfirmed (send failed; retry)"));
        return;
    }
    if (kind == "begin") {
        const auto id = packet.value("documentId").toString();
        const auto hash = packet.value("contentHash").toString();
        const auto payloadHash = packet.value("payloadHash").toString();
        if (QUuid(token).isNull() || QUuid(token).toString(QUuid::WithoutBraces) != token
            || QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id
            || hash.size() != 64 || payloadHash.size() != 64) return;
        const auto total = packet.value("total");
        if (documentTransferBusy() || store->documentImportBusy() || !total.isDouble()
            || total.toDouble() != total.toInt() || total.toInt() <= 0
            || total.toInt() > DataStore::kChunkedDocumentPayloadLimit) {
            const QJsonObject receipt{{"transferId", token}, {"documentId", id}, {"contentHash", hash}, {"accepted", false}};
            sync_manager_->sendDocumentReceipt(peer, QJsonDocument(receipt).toJson(QJsonDocument::Compact));
            return;
        }
        auto* timer = new QTimer(this);
        timer->setSingleShot(true);
        incoming_document_transfer_ = IncomingDocumentTransfer{peer, token, id, hash, store->attachmentSessionId(),
            payloadHash, sync_manager_->documentConnection(peer), timer, {}, total.toInt()};
        connect(timer, &QTimer::timeout, this, [this] { finishIncomingDocumentTransfer(false, tr("Incoming copy unconfirmed (transfer timed out)")); });
        timer->start(15000);
        emit documentTransferBusyChanged();
    } else {
        if (!incoming_document_transfer_ || incoming_document_transfer_->peer != peer
            || incoming_document_transfer_->token != token || !incoming_document_transfer_->connection
            || incoming_document_transfer_->connection != sync_manager_->documentConnection(peer)
            || incoming_document_transfer_->session != store->attachmentSessionId()) return;
        if (kind == "cancel") { finishIncomingDocumentTransfer(false, tr("Incoming copy cancelled")); return; }
        if (kind != "data") return;
        auto& transfer = *incoming_document_transfer_;
        const auto offset = packet.value("offset");
        const auto decoded = QByteArray::fromBase64Encoding(packet.value("bytes").toString().toLatin1(),
            QByteArray::AbortOnBase64DecodingErrors);
        if (!offset.isDouble() || offset.toDouble(-1) != transfer.payload.size() || !decoded
            || decoded.decoded.isEmpty() || decoded.decoded.size() > network::SyncManager::DOCUMENT_CHUNK_BYTES
            || decoded.decoded.size() > transfer.total - transfer.payload.size()) {
            finishIncomingDocumentTransfer(false, tr("Incoming copy rejected (invalid chunk)"));
            return;
        }
        transfer.payload.append(decoded.decoded);
        transfer.timer->start(15000);
        if (transfer.payload.size() == transfer.total) {
            const auto document = QJsonDocument::fromJson(transfer.payload).object();
            const auto session = transfer.session;
            const auto generation = snapshot_session_generation_;
            const auto bytes = transfer.payload;
            const bool verified = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) == transfer.payloadHash
                && document.value("documentId").toString() == transfer.documentId
                && document.value("contentHash").toString() == transfer.hash;
            const auto documentOutcome = verified ? store->applyIncomingDocument(bytes, session, true) : QString();
            const bool accepted = !documentOutcome.isEmpty();
            if (generation == snapshot_session_generation_ && incoming_document_transfer_)
                finishIncomingDocumentTransfer(accepted, accepted
                    ? tr("Incoming copy received · %1").arg(documentOutcomeLabel(documentOutcome))
                    : tr("Incoming copy rejected (validation/save failed)"), documentOutcome);
            return;
        }
    }
    if (!incoming_document_transfer_ || incoming_document_transfer_->token != token) return;
    const auto documentId = incoming_document_transfer_->documentId;
    const int offset = incoming_document_transfer_->payload.size();
    const int percent = offset * 100 / incoming_document_transfer_->total;
    emit documentCopyStatus(documentId, tr("Receiving copy · %1%").arg(percent), QStringLiteral("incoming"));
    if (!incoming_document_transfer_ || incoming_document_transfer_->token != token) return;
    const QJsonObject next{{"kind", "next"}, {"transferId", token}, {"offset", offset}};
    if (!sync_manager_->sendDocumentChunk(peer, QJsonDocument(next).toJson(QJsonDocument::Compact)))
        finishIncomingDocumentTransfer(false, tr("Incoming copy unconfirmed (connection lost)"));
}

void SyncController::flushPendingSend() {
    if (outbound_coordinator_) {
        outbound_coordinator_->flushPendingSend();
    }
}

void SyncController::resetSyncSessionState() {
    document_auto_sync_timer_.stop();
    document_auto_sync_pending_ = false;
    document_auto_sync_retries_ = 0;
    document_auto_sync_peers_.clear();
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
