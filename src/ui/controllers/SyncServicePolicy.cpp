#include "ui/controllers/SyncServicePolicy.hpp"

#include "core/types.hpp"
#include "network/hello_policy.hpp"
#include "ui/DataStore.hpp"
#include "ui/controllers/ShareContactService.hpp"
#include "ui/controllers/SyncController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <algorithm>
#include <memory>

namespace zinc::ui {

namespace {

constexpr int kReconnectTickMs = 1000;
constexpr int kExpiryTickMs = 5000;
constexpr qint64 kIncompatibleCooldownMs = 60000;

void set_error(QString* out, const QString& message) {
    if (out) {
        *out = message;
    }
}

QString normalize_fingerprint(QString value) {
    value.remove(QLatin1Char('-'));
    value.remove(QLatin1Char(' '));
    return value.trimmed().toUpper();
}

QStringList paired_legacy_names_from(DataStore* store) {
    QStringList names;
    if (!store) {
        return names;
    }
    for (const auto& entry : store->getPairedDevices()) {
        names.append(entry.toMap().value(QStringLiteral("workspaceName")).toString());
    }
    return names;
}

} // namespace

SyncServicePolicy::SyncServicePolicy(DataStore* store,
                                     SyncController* controller,
                                     SyncPolicyConfig config,
                                     QObject* parent)
    : QObject(parent)
    , store_(store)
    , controller_(controller)
    , config_(std::move(config))
{
    reconnect_timer_.setInterval(kReconnectTickMs);
    connect(&reconnect_timer_, &QTimer::timeout, this, &SyncServicePolicy::onReconnectTick);

    expiry_timer_.setInterval(kExpiryTickMs);
    connect(&expiry_timer_, &QTimer::timeout, this, &SyncServicePolicy::pruneExpiredRequests);
}

SyncServicePolicy::~SyncServicePolicy() {
    reconnect_timer_.stop();
    expiry_timer_.stop();
    disconnectPolicySignals();
}

bool SyncServicePolicy::start(QString* error) {
    reconnect_timer_.stop();
    expiry_timer_.stop();
    disconnectPolicySignals();

    if (!store_ || !store_->isReady() || !controller_) {
        set_error(error, QStringLiteral("Sync service requires a ready DataStore and SyncController")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    const auto trimmedBind = config_.bindAddress.trimmed();
    const QHostAddress bindAddress = trimmedBind.isEmpty()
        ? QHostAddress(QHostAddress::Any)
        : QHostAddress(trimmedBind);
    if (!trimmedBind.isEmpty() && bindAddress.isNull()) {
        set_error(error, QStringLiteral("Invalid bind address: %1").arg(trimmedBind)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    if (config_.port < 0 || config_.port > 65535) {
        set_error(error, QStringLiteral("Invalid sync port: %1").arg(config_.port)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    controller_->setBindAddress(bindAddress);
    controller_->setPreferredPort(static_cast<uint16_t>(config_.port));
    controller_->setAllowPortFallback(config_.allowPortFallback);
    controller_->setDiscoveryEnabled(config_.discovery);
    controller_->setDiscoveryBackend(config_.discoveryBackend);
    controller_->setSyncEnabledInMemory(config_.enabled);
    controller_->setLocalAutoSyncEnabled(config_.autoSync);

    if (!config_.enabled) {
        return true;
    }

    loadPendingRequests();
    connectPolicySignals();

    const auto settingsPath = store_->syncSettingsPath();
    std::unique_ptr<QSettings> syncSettings = settingsPath.isEmpty()
        ? std::make_unique<QSettings>()
        : std::make_unique<QSettings>(settingsPath, QSettings::IniFormat);
    const auto storedName = syncSettings->value(QStringLiteral("sync/workspace_name")).toString();
    const auto legacyName = network::is_valid_legacy_workspace_name(storedName)
        ? storedName.trimmed()
        : network::initial_legacy_workspace_name(paired_legacy_names_from(store_));

    QString effectiveDeviceName = config_.deviceName.trimmed();
    if (effectiveDeviceName.isEmpty()) {
        effectiveDeviceName = QHostInfo::localHostName().trimmed();
    }
    if (effectiveDeviceName.isEmpty()) {
        effectiveDeviceName = QStringLiteral("Zinc Service"); // i18n-ignore: advertised to peers
    }

    QString capturedError;
    const auto errConn = connect(controller_, &SyncController::error, this,
        [&capturedError](const QString& message) {
            if (capturedError.isEmpty()) {
                capturedError = message;
            }
        });

    store_->setUserNameOverride(config_.userName.trimmed());
    store_->setUserNameFallback(effectiveDeviceName);

    const bool configured = controller_->configure(legacyName, effectiveDeviceName);
    bool started = false;
    if (configured) {
        controller_->setSyncEnabledInMemory(true);
        started = controller_->startSync();
    }
    disconnect(errConn);

    if (!configured || !started) {
        disconnectPolicySignals();
        set_error(error, capturedError.isEmpty() ? QStringLiteral("Failed to start sync service") : capturedError); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    if (!share_service_) {
        share_service_ = new ShareContactService(controller_, this);
    }
    share_service_->setEnabled(true);
    share_service_->refreshContacts();

    reconnect_timer_.start();
    expiry_timer_.start();
    return true;
}

void SyncServicePolicy::connectPolicySignals() {
    auto notifyIfLocalMutation = [this]() {
        if (controller_ && !controller_->applyingIncomingSnapshots() && config_.autoSync) {
            controller_->notifyLocalContentChanged();
        }
    };

    policy_connections_.append(connect(store_, &DataStore::pagesChanged, this, notifyIfLocalMutation));
    policy_connections_.append(connect(store_, &DataStore::pageContentChanged, this,
        [notifyIfLocalMutation](const QString&) { notifyIfLocalMutation(); }));
    policy_connections_.append(connect(store_, &DataStore::attachmentsChanged, this, notifyIfLocalMutation));
    policy_connections_.append(connect(store_, &DataStore::notebooksChanged, this, notifyIfLocalMutation));

    policy_connections_.append(connect(controller_, &SyncController::syncingChanged, this, [this]() {
        if (controller_ && controller_->isSyncing()) {
            sendHeadlessPresence();
        }
    }));

    policy_connections_.append(connect(controller_, &SyncController::peerConnected, this,
        [this](const QString& deviceId) {
            resetPeerBackoff(deviceId);
            if (controller_ && controller_->isSyncing()) {
                sendHeadlessPresence();
            }
        }));

    policy_connections_.append(connect(controller_, &SyncController::peerHelloReceived, this,
        [this](const QString& deviceId, const QString& deviceName, const QString& host, int port) {
            resetPeerBackoff(deviceId);
            if (!store_ || !store_->isDevicePaired(deviceId)) {
                return;
            }
            if (!deviceName.trimmed().isEmpty()) {
                store_->setPairedDeviceName(deviceId, deviceName);
            }
            if (!host.trimmed().isEmpty() && port > 0) {
                store_->updatePairedDeviceEndpoint(deviceId, host, port);
            }
        }));

    policy_connections_.append(connect(controller_, &SyncController::peerDiscovered, this,
        [this](const QString& deviceId, const QString& deviceName, const QString& host, int port) {
            if (!store_ || !store_->isDevicePaired(deviceId)) {
                return;
            }
            if (!deviceName.trimmed().isEmpty()) {
                store_->setPairedDeviceName(deviceId, deviceName);
            }
            if (!host.trimmed().isEmpty() && port > 0) {
                store_->updatePairedDeviceEndpoint(deviceId, host, port);
            }
        }));

    policy_connections_.append(connect(controller_, &SyncController::peerIdentityMismatch, this,
        [this](const QString& expectedDeviceId, const QString&, const QString&, const QString&, int) {
            setPeerCooldown(expectedDeviceId, kIncompatibleCooldownMs);
        }));

    policy_connections_.append(connect(controller_, &SyncController::peerSchemaMismatch, this,
        [this](const QString& deviceId, int, int, const QString&, const QString&, int) {
            setPeerCooldown(deviceId, kIncompatibleCooldownMs);
        }));

    policy_connections_.append(connect(controller_, &SyncController::peerClientVersionIncompatible, this,
        [this](const QString& deviceId, const QString&, const QString&, const QString&, const QString&, int) {
            setPeerCooldown(deviceId, kIncompatibleCooldownMs);
        }));

    policy_connections_.append(connect(controller_, &SyncController::peerApprovalRequired, this,
        [this](const QString& deviceId, const QString& deviceName, const QString& host, int port, const QString& userName) {
            if (!store_ || !controller_) {
                return;
            }
            if (store_->isDevicePaired(deviceId)) {
                if (!host.trimmed().isEmpty() && port > 0) {
                    store_->updatePairedDeviceEndpoint(deviceId, host, port);
                }
                controller_->approvePeer(deviceId, true);
                return;
            }
            if (store_->isDeviceUnpaired(deviceId)) {
                controller_->approvePeer(deviceId, false);
                return;
            }
            PendingPeerRequest req;
            req.kind = QStringLiteral("approval");
            req.deviceId = deviceId;
            req.deviceName = deviceName;
            req.host = host;
            req.userName = userName;
            req.port = port;
            req.publicKeyFingerprint = controller_->peerPublicKeyFingerprint(deviceId);
            enqueuePendingRequest(std::move(req));
        }));

    policy_connections_.append(connect(controller_, &SyncController::pairingRequestReceived, this,
        [this](const QString& deviceId, const QString& deviceName, const QString& host, int port, const QString& userName) {
            if (!store_ || !controller_) {
                return;
            }
            if (store_->isDeviceUnpaired(deviceId)) {
                controller_->sendPairingResponse(deviceId, false, QStringLiteral("blocked")); // i18n-ignore: protocol reason
                controller_->approvePeer(deviceId, false);
                return;
            }
            if (store_->isDevicePaired(deviceId)) {
                controller_->sendPairingResponse(deviceId, true, QString());
                controller_->approvePeer(deviceId, true);
                return;
            }
            PendingPeerRequest req;
            req.kind = QStringLiteral("pairing");
            req.deviceId = deviceId;
            req.deviceName = deviceName;
            req.host = host;
            req.userName = userName;
            req.port = port;
            req.publicKeyFingerprint = controller_->peerPublicKeyFingerprint(deviceId);
            enqueuePendingRequest(std::move(req));
        }));

    policy_connections_.append(connect(controller_, &SyncController::directShareRequestReceived, this,
        [this](const QString& deviceId,
               const QString& deviceName,
               const QString& userName,
               const QString& host,
               int port,
               const QString& shareChannelId) {
            if (!store_ || !controller_) {
                return;
            }
            const bool blocked = store_->isDeviceUnpaired(deviceId);
            if (blocked || config_.incomingDirectShares != QLatin1String("queue")) {
                controller_->respondToDirectShare(
                    deviceId, shareChannelId, shareUserName(), false, blocked,
                    QStringLiteral("rejected")); // i18n-ignore: protocol reason
                return;
            }
            PendingPeerRequest req;
            req.kind = QStringLiteral("direct-share");
            req.deviceId = deviceId;
            req.deviceName = deviceName;
            req.host = host;
            req.userName = userName;
            req.shareChannelId = shareChannelId;
            req.port = port;
            req.publicKeyFingerprint = controller_->peerPublicKeyFingerprint(deviceId);
            enqueuePendingRequest(std::move(req));
        }));

    policy_connections_.append(connect(controller_, &SyncController::directShareResponseReceived,
                                       this, &SyncServicePolicy::onDirectShareResponse));
}

void SyncServicePolicy::disconnectPolicySignals() {
    for (const auto& conn : policy_connections_) {
        disconnect(conn);
    }
    policy_connections_.clear();
}

void SyncServicePolicy::sendHeadlessPresence() {
    if (controller_) {
        controller_->sendPresence(QString{}, -1, -1, config_.autoSync, QString{});
    }
}

void SyncServicePolicy::resetPeerBackoff(const QString& deviceId) {
    peer_retry_state_.remove(deviceId);
}

void SyncServicePolicy::setPeerCooldown(const QString& deviceId, qint64 cooldownMs) {
    if (deviceId.isEmpty()) {
        return;
    }
    auto& state = peer_retry_state_[deviceId];
    state.nextAttemptMs = QDateTime::currentMSecsSinceEpoch() + cooldownMs;
}

void SyncServicePolicy::reconnectEndpoint(const QString& retryKey,
                                          bool connected,
                                          qint64 nowMs,
                                          const std::function<void()>& connectFn) {
    if (connected) {
        peer_retry_state_.remove(retryKey);
        return;
    }
    const int minMs = std::max(100, config_.reconnectMinMs);
    const int maxMs = std::max(minMs, config_.reconnectMaxMs);
    auto& state = peer_retry_state_[retryKey];
    if (nowMs < state.nextAttemptMs) {
        return;
    }
    connectFn();
    const int shift = std::min(state.attempt, 20);
    const qint64 delay = std::min<qint64>(maxMs, static_cast<qint64>(minMs) * (1LL << shift));
    state.attempt += 1;
    state.nextAttemptMs = nowMs + delay;
}

void SyncServicePolicy::onReconnectTick() {
    if (!controller_ || !controller_->isSyncing() || !store_) {
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

    for (const auto& entry : store_->getPairedDevices()) {
        const auto map = entry.toMap();
        const auto deviceId = map.value(QStringLiteral("deviceId")).toString();
        const auto host = map.value(QStringLiteral("host")).toString().trimmed();
        const int port = map.value(QStringLiteral("port")).toInt();
        if (deviceId.isEmpty() || host.isEmpty() || port <= 0 || port > 65535) {
            continue;
        }
        reconnectEndpoint(deviceId, controller_->isPeerConnected(deviceId), nowMs, [&]() {
            controller_->connectToPeer(deviceId, host, port);
        });
    }

    // Shared contacts use pairing-only connections that carry only their granted pages.
    if (share_service_) {
        for (const auto& contact : share_service_->contacts()) {
            if (!contact.hasEndpoint()) {
                continue;
            }
            const auto id = contact.contactId;
            reconnectEndpoint(QStringLiteral("share:") + id, share_service_->isContactReady(id), nowMs,
                              [&]() { share_service_->connectContact(id); });
        }
    }
}

void SyncServicePolicy::enqueuePendingRequest(PendingPeerRequest request) {
    pruneExpiredRequests();

    const auto now = QDateTime::currentDateTimeUtc();
    request.receivedAt = now;
    request.expiresAt = now.addSecs(std::max(1, config_.pairingRequestTtlSec));

    for (qsizetype i = 0; i < pending_requests_.size(); ++i) {
        if (pending_requests_[i].deviceId == request.deviceId) {
            pending_requests_[i] = std::move(request);
            savePendingRequests();
            emit pendingRequestsChanged();
            return;
        }
    }

    const int limit = std::max(0, config_.maxPendingPairings);
    if (limit == 0 || pending_requests_.size() >= limit) {
        if (controller_) {
            if (request.kind == QLatin1String("pairing")) {
                controller_->sendPairingResponse(request.deviceId, false, QStringLiteral("busy")); // i18n-ignore: protocol reason
                controller_->approvePeer(request.deviceId, false);
            } else if (request.kind == QLatin1String("approval")) {
                controller_->approvePeer(request.deviceId, false);
            } else if (request.kind == QLatin1String("direct-share")) {
                controller_->respondToDirectShare(
                    request.deviceId, request.shareChannelId, shareUserName(),
                    false, false, QStringLiteral("busy")); // i18n-ignore: protocol reason
            }
        }
        return;
    }

    pending_requests_.append(std::move(request));
    savePendingRequests();
    emit pendingRequestsChanged();
}

void SyncServicePolicy::pruneExpiredRequests() {
    const auto now = QDateTime::currentDateTimeUtc();
    bool changed = false;
    for (qsizetype i = pending_requests_.size() - 1; i >= 0; --i) {
        const auto& req = pending_requests_.at(i);
        if (req.expiresAt.isValid() && req.expiresAt <= now) {
            if (controller_) {
                if (req.kind == QLatin1String("pairing")) {
                    controller_->sendPairingResponse(req.deviceId, false, QStringLiteral("expired")); // i18n-ignore: protocol reason
                    controller_->approvePeer(req.deviceId, false);
                } else if (req.kind == QLatin1String("approval")) {
                    controller_->approvePeer(req.deviceId, false);
                } else if (req.kind == QLatin1String("direct-share")) {
                    controller_->respondToDirectShare(
                        req.deviceId, req.shareChannelId, shareUserName(),
                        false, false, QStringLiteral("expired")); // i18n-ignore: protocol reason
                }
            }
            pending_requests_.removeAt(i);
            changed = true;
        }
    }
    if (changed) {
        savePendingRequests();
        emit pendingRequestsChanged();
    }
}

QString SyncServicePolicy::pendingPairingsFilePath() const {
    const auto dir = config_.stateDir.trimmed();
    if (dir.isEmpty()) {
        return {};
    }
    return QDir(dir).filePath(QStringLiteral("pending-pairings.json"));
}

void SyncServicePolicy::loadPendingRequests() {
    pending_requests_.clear();
    const auto path = pendingPairingsFilePath();
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return;
    }

    const auto doc = QJsonDocument::fromJson(file.readAll());
    QJsonArray array;
    if (doc.isArray()) {
        array = doc.array();
    } else if (doc.isObject()) {
        array = doc.object().value(QStringLiteral("requests")).toArray();
    }

    const auto now = QDateTime::currentDateTimeUtc();
    const int limit = std::max(0, config_.maxPendingPairings);
    bool pruned = false;

    for (const auto& value : array) {
        const auto obj = value.toObject();
        PendingPeerRequest req;
        req.kind = obj.value(QStringLiteral("kind")).toString();
        req.deviceId = obj.value(QStringLiteral("deviceId")).toString();
        req.deviceName = obj.value(QStringLiteral("deviceName")).toString();
        req.host = obj.value(QStringLiteral("host")).toString();
        req.userName = obj.value(QStringLiteral("userName")).toString();
        req.publicKeyFingerprint = obj.value(QStringLiteral("publicKeyFingerprint")).toString();
        req.shareChannelId = obj.value(QStringLiteral("shareChannelId")).toString();
        req.port = obj.value(QStringLiteral("port")).toInt();
        req.receivedAt = QDateTime::fromString(obj.value(QStringLiteral("receivedAt")).toString(), Qt::ISODate);
        req.expiresAt = QDateTime::fromString(obj.value(QStringLiteral("expiresAt")).toString(), Qt::ISODate);

        if (req.kind.isEmpty() || req.deviceId.isEmpty() || !req.expiresAt.isValid() || req.expiresAt <= now) {
            pruned = true;
            continue;
        }
        if (limit > 0 && pending_requests_.size() >= limit) {
            pruned = true;
            break;
        }
        pending_requests_.append(std::move(req));
    }

    if (pruned) {
        savePendingRequests();
    }
}

void SyncServicePolicy::savePendingRequests() const {
    const auto path = pendingPairingsFilePath();
    if (path.isEmpty()) {
        return;
    }

    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonArray array;
    for (const auto& req : pending_requests_) {
        QJsonObject obj;
        obj.insert(QStringLiteral("kind"), req.kind);
        obj.insert(QStringLiteral("deviceId"), req.deviceId);
        obj.insert(QStringLiteral("deviceName"), req.deviceName);
        obj.insert(QStringLiteral("host"), req.host);
        obj.insert(QStringLiteral("userName"), req.userName);
        obj.insert(QStringLiteral("publicKeyFingerprint"), req.publicKeyFingerprint);
        obj.insert(QStringLiteral("shareChannelId"), req.shareChannelId);
        obj.insert(QStringLiteral("port"), req.port);
        obj.insert(QStringLiteral("receivedAt"), req.receivedAt.toUTC().toString(Qt::ISODate));
        obj.insert(QStringLiteral("expiresAt"), req.expiresAt.toUTC().toString(Qt::ISODate));
        array.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("requests"), array);

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) {
        return;
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    out.commit();
}

QVariantMap SyncServicePolicy::pendingRequestToMap(const PendingPeerRequest& req) {
    return {
        {QStringLiteral("kind"), req.kind},
        {QStringLiteral("deviceId"), req.deviceId},
        {QStringLiteral("deviceName"), req.deviceName},
        {QStringLiteral("host"), req.host},
        {QStringLiteral("port"), req.port},
        {QStringLiteral("userName"), req.userName},
        {QStringLiteral("publicKeyFingerprint"), req.publicKeyFingerprint},
        {QStringLiteral("shareChannelId"), req.shareChannelId},
        {QStringLiteral("receivedAt"), req.receivedAt.toUTC().toString(Qt::ISODate)},
        {QStringLiteral("expiresAt"), req.expiresAt.toUTC().toString(Qt::ISODate)},
    };
}

QVariantList SyncServicePolicy::pendingRequestsVariantList() const {
    const auto now = QDateTime::currentDateTimeUtc();
    QVariantList out;
    for (const auto& req : pending_requests_) {
        if (req.expiresAt.isValid() && req.expiresAt <= now) {
            continue;
        }
        out.append(pendingRequestToMap(req));
    }
    return out;
}

QVariantList SyncServicePolicy::listPendingRequests() {
    pruneExpiredRequests();
    return pendingRequestsVariantList();
}

bool SyncServicePolicy::approvePendingRequest(const QString& deviceId,
                                              const QString& expectedFingerprint,
                                              QString* error) {
    pruneExpiredRequests();
    if (!store_ || !controller_) {
        set_error(error, QStringLiteral("Sync service is not initialized")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    const auto trimmedId = deviceId.trimmed();
    qsizetype index = -1;
    for (qsizetype i = 0; i < pending_requests_.size(); ++i) {
        if (pending_requests_.at(i).deviceId == trimmedId) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        set_error(error, QStringLiteral("No pending request found for device %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    const auto req = pending_requests_.at(index);
    const auto normalizedExpected = normalize_fingerprint(expectedFingerprint);
    if (!normalizedExpected.isEmpty()) {
        const auto normalizedActual = normalize_fingerprint(req.publicKeyFingerprint);
        if (normalizedActual.isEmpty() || normalizedActual != normalizedExpected) {
            set_error(error, QStringLiteral("Public key fingerprint mismatch for device %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
            return false;
        }
    }

    const auto storedName = req.deviceName.trimmed().isEmpty()
        ? QStringLiteral("Paired device") // i18n-ignore: stored device name
        : req.deviceName.trimmed();

    if (req.kind == QLatin1String("pairing")) {
        controller_->sendPairingResponse(req.deviceId, true, QString());
        store_->savePairedDevice(req.deviceId, storedName);
        if (!req.host.trimmed().isEmpty() && req.port > 0) {
            store_->updatePairedDeviceEndpoint(req.deviceId, req.host.trimmed(), req.port);
        }
        controller_->approvePeer(req.deviceId, true);
    } else if (req.kind == QLatin1String("approval")) {
        store_->savePairedDevice(req.deviceId, storedName);
        if (!req.host.trimmed().isEmpty() && req.port > 0) {
            store_->updatePairedDeviceEndpoint(req.deviceId, req.host.trimmed(), req.port);
        }
        controller_->approvePeer(req.deviceId, true);
    } else if (req.kind == QLatin1String("direct-share")) {
        if (!controller_->respondToDirectShare(
                req.deviceId, req.shareChannelId, shareUserName(), true, false, QString())) {
            set_error(error, QStringLiteral("Could not send the share response to device %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
            return false;
        }
        const auto displayName = req.userName.trimmed().isEmpty() ? storedName : req.userName.trimmed();
        store_->saveSharedContact(req.deviceId, displayName, req.deviceName.trimmed(),
                                  req.shareChannelId, req.host.trimmed(), req.port);
    } else {
        set_error(error, QStringLiteral("Unknown pending request kind: %1").arg(req.kind)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    pending_requests_.removeAt(index);
    savePendingRequests();
    emit pendingRequestsChanged();
    return true;
}

bool SyncServicePolicy::rejectPendingRequest(const QString& deviceId,
                                             bool block,
                                             const QString& reason,
                                             QString* error) {
    pruneExpiredRequests();
    if (!store_ || !controller_) {
        set_error(error, QStringLiteral("Sync service is not initialized")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    const auto trimmedId = deviceId.trimmed();
    qsizetype index = -1;
    for (qsizetype i = 0; i < pending_requests_.size(); ++i) {
        if (pending_requests_.at(i).deviceId == trimmedId) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        set_error(error, QStringLiteral("No pending request found for device %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    const auto req = pending_requests_.at(index);
    const auto effectiveReason = reason.trimmed().isEmpty()
        ? QStringLiteral("rejected") // i18n-ignore: protocol reason
        : reason.trimmed();

    if (req.kind == QLatin1String("pairing")) {
        controller_->sendPairingResponse(req.deviceId, false, effectiveReason);
        controller_->approvePeer(req.deviceId, false);
    } else if (req.kind == QLatin1String("approval")) {
        controller_->approvePeer(req.deviceId, false);
    } else if (req.kind == QLatin1String("direct-share")) {
        controller_->respondToDirectShare(
            req.deviceId, req.shareChannelId, shareUserName(), false, block, effectiveReason);
    }

    if (block) {
        store_->addUnpairedDevice(req.deviceId, req.deviceName, req.host);
    }

    pending_requests_.removeAt(index);
    savePendingRequests();
    emit pendingRequestsChanged();
    return true;
}

bool SyncServicePolicy::requestPairing(const QString& host,
                                       int port,
                                       const QString& deviceId,
                                       QString* error) {
    if (!controller_ || !controller_->isSyncing()) {
        set_error(error, QStringLiteral("Sync must be running before requesting pairing")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        set_error(error, QStringLiteral("Invalid peer host or port")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    QString capturedError;
    const auto errConn = connect(controller_, &SyncController::error, this,
        [&capturedError](const QString& message) {
            if (capturedError.isEmpty()) {
                capturedError = message;
            }
        });

    const auto trimmedId = deviceId.trimmed();
    bool ok = false;
    if (trimmedId.isEmpty()) {
        ok = controller_->requestDevicePairingByHost(trimmedHost, port);
    } else {
        if (!Uuid::parse(trimmedId.toStdString())) {
            disconnect(errConn);
            set_error(error, QStringLiteral("Invalid peer device ID: %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
            return false;
        }
        ok = controller_->requestDevicePairing(trimmedId, trimmedHost, port);
    }
    disconnect(errConn);

    if (!ok) {
        set_error(error, capturedError.isEmpty() ? QStringLiteral("Failed to request pairing") : capturedError); // i18n-ignore: daemon control protocol text stays English
    }
    return ok;
}

bool SyncServicePolicy::unpairDevice(const QString& deviceId, QString* error) {
    if (!store_ || !controller_) {
        set_error(error, QStringLiteral("Sync service is not initialized")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    const auto trimmedId = deviceId.trimmed();
    if (trimmedId.isEmpty() || !Uuid::parse(trimmedId.toStdString())) {
        set_error(error, QStringLiteral("Invalid peer device ID")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    if (!store_->isDevicePaired(trimmedId)) {
        set_error(error, QStringLiteral("Device %1 is not paired").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }

    controller_->unpairDevice(trimmedId);
    peer_retry_state_.remove(trimmedId);

    bool removedPending = false;
    for (qsizetype i = pending_requests_.size() - 1; i >= 0; --i) {
        if (pending_requests_.at(i).deviceId == trimmedId) {
            pending_requests_.removeAt(i);
            removedPending = true;
        }
    }
    if (removedPending) {
        savePendingRequests();
        emit pendingRequestsChanged();
    }
    return true;
}

bool SyncServicePolicy::unblockDevice(const QString& deviceId, QString* error) {
    if (!store_) {
        set_error(error, QStringLiteral("Sync service is not initialized")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    const auto trimmedId = deviceId.trimmed();
    if (trimmedId.isEmpty()) {
        set_error(error, QStringLiteral("Invalid peer device ID")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    if (!store_->isDeviceUnpaired(trimmedId)) {
        set_error(error, QStringLiteral("Device %1 is not blocked").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    store_->removeUnpairedDevice(trimmedId);
    return true;
}

void SyncServicePolicy::triggerSyncNow() {
    peer_retry_state_.clear();
    if (!controller_ || !store_ || !controller_->isSyncing()) {
        return;
    }
    for (const auto& entry : store_->getPairedDevices()) {
        const auto map = entry.toMap();
        const auto deviceId = map.value(QStringLiteral("deviceId")).toString();
        const auto host = map.value(QStringLiteral("host")).toString().trimmed();
        const int port = map.value(QStringLiteral("port")).toInt();
        if (deviceId.isEmpty() || host.isEmpty() || port <= 0 || port > 65535) {
            continue;
        }
        if (!controller_->isPeerConnected(deviceId)) {
            controller_->connectToPeer(deviceId, host, port);
        }
    }
    if (share_service_) {
        for (const auto& contact : share_service_->contacts()) {
            if (!share_service_->isContactReady(contact.contactId)) {
                share_service_->connectContact(contact.contactId);
            } else {
                share_service_->sendPages(contact.contactId);
            }
        }
    }
    controller_->requestManualSync();
}

QString SyncServicePolicy::shareUserName() const {
    const auto configured = config_.userName.trimmed();
    if (!configured.isEmpty()) {
        return configured;
    }
    if (store_) {
        const auto fromStore = store_->currentUserName().trimmed();
        if (!fromStore.isEmpty()
            && fromStore.compare(QStringLiteral("This Device"), Qt::CaseInsensitive) != 0) { // i18n-ignore: placeholder comparison
            return fromStore;
        }
    }
    if (controller_) {
        const auto controllerDeviceName = controller_->deviceName().trimmed();
        if (!controllerDeviceName.isEmpty()) {
            return controllerDeviceName;
        }
    }
    const auto configuredDeviceName = config_.deviceName.trimmed();
    if (!configuredDeviceName.isEmpty()) {
        return configuredDeviceName;
    }
    const auto hostName = QHostInfo::localHostName().trimmed();
    if (!hostName.isEmpty()) {
        return hostName;
    }
    return QStringLiteral("Zinc Service"); // i18n-ignore: advertised to peers
}

QString SyncServicePolicy::requestShare(const QString& host,
                                        int port,
                                        const QString& deviceId,
                                        QString* error) {
    if (!controller_ || !controller_->isSyncing() || !share_service_) {
        set_error(error, QStringLiteral("Sync must be running before requesting a share")); // i18n-ignore: daemon control protocol text stays English
        return {};
    }
    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty() || port <= 0 || port > 65535) {
        set_error(error, QStringLiteral("Invalid peer host or port")); // i18n-ignore: daemon control protocol text stays English
        return {};
    }
    const auto trimmedId = deviceId.trimmed();
    if (!trimmedId.isEmpty() && !Uuid::parse(trimmedId.toStdString())) {
        set_error(error, QStringLiteral("Invalid peer device ID: %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
        return {};
    }

    QString capturedError;
    const auto errConn = connect(controller_, &SyncController::error, this,
        [&capturedError](const QString& message) {
            if (capturedError.isEmpty()) {
                capturedError = message;
            }
        });
    const auto userName = shareUserName();
    const auto channelId = trimmedId.isEmpty()
        ? controller_->requestDirectShareByHost(trimmedHost, port, userName)
        : controller_->requestDirectShare(trimmedId, trimmedHost, port, userName);
    disconnect(errConn);

    if (channelId.isEmpty()) {
        set_error(error, capturedError.isEmpty() ? QStringLiteral("Failed to request share") : capturedError); // i18n-ignore: daemon control protocol text stays English
        return {};
    }

    // SyncController keeps one outgoing request at a time; a new one supersedes pending ones.
    for (auto& req : outgoing_share_requests_) {
        if (req.state == QLatin1String("pending")) {
            req.state = QStringLiteral("superseded");
        }
    }
    outgoing_share_requests_.append(OutgoingShareRequest{
        channelId, trimmedHost, port, trimmedId, QStringLiteral("pending"), QString(),
        QDateTime::currentDateTimeUtc()});
    constexpr qsizetype kMaxOutgoingHistory = 16;
    while (outgoing_share_requests_.size() > kMaxOutgoingHistory) {
        outgoing_share_requests_.removeFirst();
    }
    emit outgoingShareRequestsChanged();
    return channelId;
}

void SyncServicePolicy::onDirectShareResponse(const QString& deviceId,
                                              const QString& deviceName,
                                              const QString& userName,
                                              bool accepted,
                                              bool blocked,
                                              const QString& reason,
                                              const QString& shareChannelId,
                                              const QString& host,
                                              int port) {
    auto it = std::find_if(outgoing_share_requests_.begin(), outgoing_share_requests_.end(),
        [&](const OutgoingShareRequest& req) {
            return req.channelId == shareChannelId && req.state == QLatin1String("pending");
        });
    if (it == outgoing_share_requests_.end() || !store_) {
        return; // Not a request this service made, or already answered.
    }
    it->deviceId = deviceId;
    it->reason = reason;
    it->state = accepted ? QStringLiteral("accepted")
                         : (blocked ? QStringLiteral("blocked") : QStringLiteral("rejected"));
    if (accepted) {
        const auto displayName = !userName.trimmed().isEmpty() ? userName.trimmed()
            : (!deviceName.trimmed().isEmpty() ? deviceName.trimmed()
                                               : QStringLiteral("Shared user")); // i18n-ignore: stored contact name
        // Prefer the endpoint the request was sent to: a typed host name outlives addresses.
        const auto contactHost = it->host.isEmpty() ? host : it->host;
        const int contactPort = it->port > 0 ? it->port : port;
        store_->saveSharedContact(deviceId, displayName, deviceName, shareChannelId, contactHost, contactPort);
    }
    emit outgoingShareRequestsChanged();
}

QVariantList SyncServicePolicy::listShareContacts() const {
    return share_service_ ? share_service_->contactsVariantList() : QVariantList{};
}

QVariantList SyncServicePolicy::listOutgoingShareRequests() const {
    QVariantList out;
    for (const auto& req : outgoing_share_requests_) {
        out.append(QVariantMap{
            {QStringLiteral("shareChannelId"), req.channelId},
            {QStringLiteral("host"), req.host},
            {QStringLiteral("port"), req.port},
            {QStringLiteral("deviceId"), req.deviceId},
            {QStringLiteral("state"), req.state},
            {QStringLiteral("reason"), req.reason},
            {QStringLiteral("requestedAt"), req.requestedAt.toString(Qt::ISODate)},
        });
    }
    return out;
}

bool SyncServicePolicy::removeShareContact(const QString& contactId, QString* error) {
    if (!store_) {
        set_error(error, QStringLiteral("Sync service is not initialized")); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    const auto trimmedId = contactId.trimmed();
    const auto known = share_service_ && share_service_->contact(trimmedId).has_value();
    if (!known) {
        set_error(error, QStringLiteral("No shared contact %1").arg(trimmedId)); // i18n-ignore: daemon control protocol text stays English
        return false;
    }
    // Queues revocations for everything shared with the contact and sends them while the
    // channel is still known (ShareContactService handles sharedContactRevocationReady).
    store_->removeSharedContact(trimmedId);
    peer_retry_state_.remove(QStringLiteral("share:") + trimmedId);
    return true;
}

QVariantMap SyncServicePolicy::statusSnapshot() const {
    const auto* syncManager = controller_ ? controller_->syncManager() : nullptr;
    const auto listenAddr = syncManager ? syncManager->listeningAddress() : QHostAddress{};
    const auto pending = pendingRequestsVariantList();
    return {
        {QStringLiteral("enabled"), config_.enabled},
        {QStringLiteral("syncing"), controller_ ? controller_->isSyncing() : false},
        {QStringLiteral("configured"), controller_ ? controller_->isConfigured() : false},
        {QStringLiteral("deviceId"), controller_ ? controller_->localDeviceId() : QString{}},
        {QStringLiteral("deviceName"), controller_ ? controller_->deviceName() : QString{}},
        {QStringLiteral("userName"), shareUserName()},
        {QStringLiteral("publicKeyFingerprint"), controller_ ? controller_->localPublicKeyFingerprint() : QString{}},
        {QStringLiteral("bindAddress"), listenAddr.isNull() ? config_.bindAddress : listenAddr.toString()},
        {QStringLiteral("listeningPort"), controller_ ? controller_->listeningPort() : 0},
        {QStringLiteral("discoveryEnabled"), controller_ ? controller_->discoveryEnabled() : config_.discovery},
        {QStringLiteral("autoSync"), controller_ ? controller_->localAutoSyncEnabled() : config_.autoSync},
        {QStringLiteral("peerCount"), controller_ ? controller_->peerCount() : 0},
        {QStringLiteral("pairedDeviceCount"), store_ ? store_->getPairedDevices().size() : 0},
        {QStringLiteral("pendingRequestCount"), pending.size()},
        {QStringLiteral("unresolvedConflicts"), store_ ? store_->getPageConflicts().size() : 0},
        {QStringLiteral("shareContactCount"), share_service_ ? share_service_->contacts().size() : 0},
    };
}

QVariantMap SyncServicePolicy::detailedStatus() const {
    auto out = statusSnapshot();
    out.insert(QStringLiteral("pairedDevices"), store_ ? store_->getPairedDevices() : QVariantList{});
    out.insert(QStringLiteral("connectedPeers"), controller_ ? controller_->connectedPeersInfo() : QVariantList{});
    out.insert(QStringLiteral("discoveredPeers"), controller_ ? controller_->discoveredPeers() : QVariantList{});
    out.insert(QStringLiteral("pendingRequests"), pendingRequestsVariantList());
    out.insert(QStringLiteral("unpairedDevices"), store_ ? store_->getUnpairedDevices() : QVariantList{});
    out.insert(QStringLiteral("shareContacts"), listShareContacts());
    out.insert(QStringLiteral("outgoingShareRequests"), listOutgoingShareRequests());
    return out;
}

void SyncServicePolicy::shutdown(int timeoutMs) {
    reconnect_timer_.stop();
    expiry_timer_.stop();
    disconnectPolicySignals();
    if (share_service_) {
        share_service_->setEnabled(false);
    }

    if (!controller_) {
        return;
    }

    controller_->flushPendingSend();
    controller_->flushPendingIncomingSnapshots();

    if (timeoutMs > 0 && controller_->applyingIncomingSnapshots()) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs && controller_->applyingIncomingSnapshots()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        }
        controller_->flushPendingSend();
        controller_->flushPendingIncomingSnapshots();
    }

    controller_->shutdownWorkspaceSession();
}

} // namespace zinc::ui
