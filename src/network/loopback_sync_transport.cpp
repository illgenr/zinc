#include "network/loopback_sync_transport.hpp"

#include "network/sync_manager.hpp"

#include <QMetaObject>

namespace zinc::network {

LoopbackSyncTransport::LoopbackSyncTransport(QObject* parent)
    : QObject(parent) {
}

void LoopbackSyncTransport::attach(const Uuid& deviceId,
                                   const QString& deviceName,
                                   SyncManager* manager) {
    if (deviceId.is_nil() || !manager) {
        return;
    }
    endpoints_[deviceId] = Endpoint{deviceName, manager};
}

void LoopbackSyncTransport::detach(const Uuid& deviceId) {
    endpoints_.erase(deviceId);
    for (auto it = edges_.begin(); it != edges_.end();) {
        if (it->first == deviceId || it->second == deviceId) {
            it = edges_.erase(it);
        } else {
            ++it;
        }
    }
}

bool LoopbackSyncTransport::connectPeers(const Uuid& a, const Uuid& b) {
    if (a.is_nil() || b.is_nil() || a == b) {
        return false;
    }
    auto aIt = endpoints_.find(a);
    auto bIt = endpoints_.find(b);
    if (aIt == endpoints_.end() || bIt == endpoints_.end()) {
        return false;
    }
    edges_.insert(edgeKey(a, b));

    QMetaObject::invokeMethod(aIt->second.manager, [manager = aIt->second.manager, b]() {
        manager->receiveLoopbackPeerConnected(b);
    }, Qt::QueuedConnection);
    QMetaObject::invokeMethod(bIt->second.manager, [manager = bIt->second.manager, a]() {
        manager->receiveLoopbackPeerConnected(a);
    }, Qt::QueuedConnection);
    return true;
}

void LoopbackSyncTransport::disconnectPeers(const Uuid& a, const Uuid& b) {
    edges_.erase(edgeKey(a, b));
}

bool LoopbackSyncTransport::isConnected(const Uuid& a, const Uuid& b) const {
    return edges_.find(edgeKey(a, b)) != edges_.end();
}

int LoopbackSyncTransport::connectedPeerCount(const Uuid& deviceId) const {
    int count = 0;
    for (const auto& edge : edges_) {
        if (edge.first == deviceId || edge.second == deviceId) {
            ++count;
        }
    }
    return count;
}

void LoopbackSyncTransport::send(const Uuid& senderId,
                                 MessageType type,
                                 const std::vector<uint8_t>& payload) {
    auto senderIt = endpoints_.find(senderId);
    if (senderIt == endpoints_.end()) {
        return;
    }

    const auto senderName = senderIt->second.device_name;
    for (const auto& edge : edges_) {
        Uuid recipientId;
        if (edge.first == senderId) {
            recipientId = edge.second;
        } else if (edge.second == senderId) {
            recipientId = edge.first;
        } else {
            continue;
        }

        auto recipientIt = endpoints_.find(recipientId);
        if (recipientIt == endpoints_.end() || !recipientIt->second.manager) {
            continue;
        }

        QMetaObject::invokeMethod(
            recipientIt->second.manager,
            [manager = recipientIt->second.manager, senderId, senderName, type, payload]() {
                manager->receiveLoopbackMessage(senderId, senderName, type, payload);
            },
            Qt::QueuedConnection);
    }
}

std::pair<Uuid, Uuid> LoopbackSyncTransport::edgeKey(const Uuid& a, const Uuid& b) {
    return (b < a) ? std::make_pair(b, a) : std::make_pair(a, b);
}

} // namespace zinc::network
