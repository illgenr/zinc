#include "ui/controllers/ShareContactService.hpp"

#include "core/types.hpp"
#include "network/sync_manager.hpp"
#include "ui/DataStore.hpp"
#include "ui/controllers/SyncController.hpp"

#include <QDebug>
#include <QHostAddress>

namespace zinc::ui {

namespace ds = direct_share;

ShareContactService::ShareContactService(QObject* parent)
    : ShareContactService(nullptr, parent) {}

ShareContactService::ShareContactService(SyncController* controller, QObject* parent)
    : QObject(parent) {
    send_timer_.setSingleShot(true);
    send_timer_.setInterval(kSendDebounceMs);
    connect(&send_timer_, &QTimer::timeout, this, &ShareContactService::flushScheduledSends);
    setSyncController(controller);
}

ShareContactService::~ShareContactService() {
    send_timer_.stop();
    disconnectAll();
    disconnect(controller_store_connection_);
}

SyncController* ShareContactService::syncController() const {
    return controller_.data();
}

void ShareContactService::setSyncController(SyncController* controller) {
    if (controller_ == controller) {
        return;
    }
    disconnect(controller_store_connection_);
    controller_ = controller;
    if (controller_) {
        controller_store_connection_ = connect(controller_, &SyncController::dataStoreChanged,
                                               this, &ShareContactService::rewire);
    }
    rewire();
    emit syncControllerChanged();
}

QObject* ShareContactService::syncControllerObject() const {
    return controller_.data();
}

void ShareContactService::setSyncControllerObject(QObject* controller) {
    setSyncController(qobject_cast<SyncController*>(controller));
}

void ShareContactService::setEnabled(bool enabled) {
    if (enabled_ == enabled) {
        return;
    }
    enabled_ = enabled;
    rewire();
    emit enabledChanged();
}

void ShareContactService::setDebugLogging(bool enabled) {
    if (debug_logging_ == enabled) {
        return;
    }
    debug_logging_ = enabled;
    emit debugLoggingChanged();
}

DataStore* ShareContactService::store() const {
    return store_.data();
}

bool ShareContactService::active() const {
    return enabled_ && controller_ && store_ && store_->isReady();
}

void ShareContactService::disconnectAll() {
    for (const auto& conn : std::as_const(connections_)) {
        disconnect(conn);
    }
    connections_.clear();
}

void ShareContactService::rewire() {
    disconnectAll();
    send_timer_.stop();
    scheduled_.clear();
    store_ = controller_ ? qobject_cast<DataStore*>(controller_->dataStore()) : nullptr;

    if (!enabled_ || !controller_ || !store_) {
        const bool hadContacts = !contacts_.isEmpty();
        contacts_.clear();
        contact_order_.clear();
        if (hadContacts) {
            emit contactsChanged();
        }
        return;
    }

    auto* ctrl = controller_.data();
    auto* st = store_.data();

    connections_.append(connect(ctrl, &SyncController::peerDiscovered, this,
        [this](const QString& deviceId, const QString&, const QString& host, int port) {
            if (contacts_.contains(deviceId) && controller_) {
                controller_->connectDirectSharePeer(deviceId, host, port);
            }
        }));
    connections_.append(connect(ctrl, &SyncController::peerHelloReceived,
                                this, &ShareContactService::onPeerHelloReceived));
    connections_.append(connect(ctrl, &SyncController::peerConnected, this,
        [this](const QString& deviceId) {
            const auto it = contacts_.find(deviceId);
            if (it == contacts_.end()) return;
            it->sentAvatarHash.reset();
            sendPages(deviceId);
        }));
    connections_.append(connect(ctrl, &SyncController::peerDisconnected, this,
        [this](const QString& deviceId) {
            const auto it = contacts_.find(deviceId);
            if (it != contacts_.end()) it->sentAvatarHash.reset();
        }));
    connections_.append(connect(ctrl, &SyncController::directSharePayloadReceived, this,
        [this](const QString& deviceId, const QString& shareChannelId, const QString& json) {
            applyPayload(deviceId, shareChannelId, json);
        }));

    const auto onLocalChange = [this]() { scheduleSendAll(applying_contact_id_); };
    connections_.append(connect(st, &DataStore::pagesChanged, this, onLocalChange));
    connections_.append(connect(st, &DataStore::pageContentChanged, this,
        [onLocalChange](const QString&) { onLocalChange(); }));
    // A merge of the peer's edit with ours is newer than both: send it back, including to the
    // contact whose batch is being applied, so the peer adopts it too.
    connections_.append(connect(st, &DataStore::pagesAutoMerged, this,
        [this](const QStringList&) { scheduleSendAll(); }));
    connections_.append(connect(st, &DataStore::currentUserProfileChanged, this,
        [this]() { scheduleSendAll(); }));
    connections_.append(connect(st, &DataStore::currentUserNameChanged, this,
        [this]() { scheduleSendAll(); }));
    // Emitted synchronously while the removed contact and its channel are still cached here.
    connections_.append(connect(st, &DataStore::sharedContactRevocationReady, this,
        [this](const QString& contactId) { sendPages(contactId); }));
    connections_.append(connect(st, &DataStore::sharedUsersChanged,
                                this, &ShareContactService::refreshContacts));
    connections_.append(connect(st, &DataStore::databasePathChanged,
                                this, &ShareContactService::refreshContacts));

    refreshContacts();
}

QList<ds::ShareContact> ShareContactService::contacts() const {
    QList<ds::ShareContact> out;
    out.reserve(contact_order_.size());
    for (const auto& id : contact_order_) {
        out.append(contacts_.value(id).contact);
    }
    return out;
}

QVariantList ShareContactService::contactsVariantList() const {
    QVariantList out;
    for (const auto& c : contacts()) {
        out.append(QVariantMap{
            {QStringLiteral("contactId"), c.contactId},
            {QStringLiteral("displayName"), c.displayName},
            {QStringLiteral("deviceName"), c.deviceName},
            {QStringLiteral("shareChannelId"), c.channelId},
            {QStringLiteral("host"), c.host},
            {QStringLiteral("port"), c.port},
            {QStringLiteral("ready"), isContactReady(c.contactId)},
        });
    }
    return out;
}

std::optional<ds::ShareContact> ShareContactService::contact(const QString& contactId) const {
    const auto it = contacts_.constFind(contactId.trimmed());
    if (it == contacts_.cend()) return std::nullopt;
    return it->contact;
}

void ShareContactService::refreshContacts() {
    if (!enabled_ || !controller_ || !store_) {
        return;
    }
    // A closed workspace has no contacts; the next one is read when it opens.
    const auto fresh = store_->isReady() ? ds::shareContactsFrom(store_->getSharedUsers())
                                         : QList<ds::ShareContact>{};

    QHash<QString, ContactState> next;
    QStringList order;
    QStringList toConnect;
    bool changed = fresh.size() != contacts_.size();
    for (const auto& c : fresh) {
        if (next.contains(c.contactId)) continue;
        order.append(c.contactId);
        const auto old = contacts_.constFind(c.contactId);
        ContactState state{c, std::nullopt};
        if (old != contacts_.cend() && old->contact.sameRoute(c)) {
            state.sentAvatarHash = old->sentAvatarHash;
            changed = changed || old->contact.displayName != c.displayName
                || old->contact.deviceName != c.deviceName;
        } else {
            changed = true;
            toConnect.append(c.contactId);
        }
        next.insert(c.contactId, std::move(state));
    }
    contacts_ = std::move(next);
    contact_order_ = std::move(order);
    for (auto it = scheduled_.begin(); it != scheduled_.end();) {
        it = contacts_.contains(*it) ? std::next(it) : scheduled_.erase(it);
    }
    if (changed) {
        emit contactsChanged();
    }
    for (const auto& id : std::as_const(toConnect)) {
        if (connectContact(id) && isContactReady(id)) {
            sendPages(id);
        }
    }
}

bool ShareContactService::connectContact(const QString& contactId) {
    if (!active()) return false;
    const auto it = contacts_.constFind(contactId.trimmed());
    if (it == contacts_.cend() || !it->contact.hasEndpoint() || !controller_->isSyncing()) {
        return false;
    }
    controller_->connectDirectSharePeer(it->contact.contactId, it->contact.host, it->contact.port);
    return true;
}

bool ShareContactService::isContactReady(const QString& contactId) const {
    if (!controller_ || !controller_->syncManager()) return false;
    const auto parsed = Uuid::parse(contactId.trimmed().toStdString());
    return parsed && controller_->syncManager()->isPeerReadyForPairing(*parsed);
}

void ShareContactService::scheduleSendAll(const QString& exceptContactId) {
    if (!active()) return;
    bool any = false;
    for (const auto& id : std::as_const(contact_order_)) {
        if (id == exceptContactId) continue;
        scheduled_.insert(id);
        any = true;
    }
    if (any) {
        send_timer_.start();
    }
}

void ShareContactService::flushScheduledSends() {
    const auto ids = scheduled_;
    scheduled_.clear();
    for (const auto& id : contact_order_) {
        if (ids.contains(id)) {
            sendPages(id);
        }
    }
}

bool ShareContactService::sendPages(const QString& contactId) {
    if (!active() || !applying_contact_id_.isEmpty()) {
        return false;
    }
    const auto it = contacts_.find(contactId.trimmed());
    if (it == contacts_.end()) {
        return false;
    }
    const auto& c = it->contact;
    const auto pages = store_->getSharePagesForContact(c.contactId);
    const auto revocations = store_->getPendingShareRevocations(c.contactId);
    const auto profile = ds::senderProfileFor(store_->currentUserProfile(), it->sentAvatarHash);
    const auto payload = ds::buildPagesPayload(pages, revocations, profile);
    if (debug_logging_) {
        qInfo() << "SHARESYNC: send evaluation contactId=" << c.contactId
                << "pages=" << pages.size() << "revocations=" << revocations.size()
                << "ready=" << isContactReady(c.contactId);
    }
    if (!payload) {
        return false;
    }
    if (!payload_sender_ && !isContactReady(c.contactId)) {
        connectContact(c.contactId);
        return false;
    }
    if (!revocations.isEmpty()) {
        qInfo() << "SHARESYNC: sending revocations contactId=" << c.contactId
                << "count=" << revocations.size();
    }
    const bool sent = payload_sender_
        ? payload_sender_(c.contactId, c.channelId, *payload)
        : controller_->sendDirectSharePayload(c.contactId, c.channelId, *payload);
    if (sent) {
        it->sentAvatarHash = profile.value(QStringLiteral("avatarHash")).toString();
        emit pagesSent(c.contactId);
    }
    if (debug_logging_) {
        qInfo() << "SHARESYNC: send result contactId=" << c.contactId << "sent=" << sent;
    }
    return sent;
}

bool ShareContactService::applyPayload(const QString& contactId,
                                       const QString& shareChannelId,
                                       const QString& jsonPayload) {
    if (!active()) return false;
    const auto it = contacts_.constFind(contactId.trimmed());
    if (it == contacts_.cend() || shareChannelId.trimmed() != it->contact.channelId) {
        return false;
    }
    const auto incoming = ds::parsePagesPayload(jsonPayload, it->contact.channelId);
    if (!incoming) {
        return false;
    }
    const auto id = it->contact.contactId;
    qInfo() << "SHARESYNC: receiving pages contactId=" << id
            << "pages=" << incoming->sharedPages.size()
            << "revocations=" << incoming->revokedSourcePageIds.size();

    // Store signals fire synchronously below; changes they report came from this contact.
    applying_contact_id_ = id;
    if (incoming->senderProfile) {
        store_->applySharedUserProfile(id, *incoming->senderProfile);
    }
    store_->applyIncomingSharedPages(id, incoming->sharedPages);
    store_->revokeIncomingSharedPages(id, incoming->revokedSourcePageIds);
    applying_contact_id_.clear();
    emit pagesReceived(id);
    return true;
}

void ShareContactService::onPeerHelloReceived(const QString& deviceId,
                                              const QString& deviceName,
                                              const QString& host,
                                              int port) {
    const auto it = contacts_.constFind(deviceId);
    if (it == contacts_.cend() || !store_) {
        return;
    }
    sendPages(deviceId);
    const auto c = it->contact;
    const auto trimmedDisplay = c.displayName.trimmed();
    const auto trimmedDevice = deviceName.trimmed();
    const auto peerUser = controller_ ? controller_->peerUserName(deviceId).trimmed() : QString{};
    const auto isPlaceholder = [](const QString& v) {
        return v.isEmpty() || v.compare(QStringLiteral("This Device"), Qt::CaseInsensitive) == 0; // i18n-ignore: placeholder comparison
    };
    const auto displayName = !isPlaceholder(peerUser)
        ? peerUser
        : (isPlaceholder(trimmedDisplay) && !isPlaceholder(trimmedDevice) ? trimmedDevice : c.displayName);
    // The Hello carries the peer's current address and listen port; keep them for reconnects,
    // without overwriting a saved hostname (e.g. a Tailscale or LAN name) with a raw IP.
    QHostAddress parsedHost;
    const bool storedIsIp = c.host.trimmed().isEmpty() || parsedHost.setAddress(c.host.trimmed());
    const auto nextHost = storedIsIp ? host.trimmed() : c.host.trimmed();
    if (nextHost != c.host || port != c.port || deviceName != c.deviceName || displayName != c.displayName) {
        store_->saveSharedContact(deviceId, displayName, deviceName, c.channelId, nextHost, port);
    }
}

} // namespace zinc::ui
