#include "network/loopback_sync_transport.hpp"

#include "network/sync_manager.hpp"

#include <QMetaObject>
#include <QPointer>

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
    for (auto it = edges_.begin(); it != edges_.end();) {
        if (it->first == deviceId || it->second == deviceId) {
            const auto edge = *it++;
            disconnectPeers(edge.first, edge.second);
        } else {
            ++it;
        }
    }
    endpoints_.erase(deviceId);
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

    QMetaObject::invokeMethod(aIt->second.manager, [manager = aIt->second.manager, b,
        peer = QPointer<SyncManager>(bIt->second.manager),
        generation = aIt->second.manager->sessionGeneration(),
        peerGeneration = bIt->second.manager->sessionGeneration()]() {
        if (manager->sessionGeneration() != generation || !peer ||
            peer->sessionGeneration() != peerGeneration) return;
        manager->receiveLoopbackPeerConnected(b);
    }, Qt::QueuedConnection);
    QMetaObject::invokeMethod(bIt->second.manager, [manager = bIt->second.manager, a,
        peer = QPointer<SyncManager>(aIt->second.manager),
        generation = bIt->second.manager->sessionGeneration(),
        peerGeneration = aIt->second.manager->sessionGeneration()]() {
        if (manager->sessionGeneration() != generation || !peer ||
            peer->sessionGeneration() != peerGeneration) return;
        manager->receiveLoopbackPeerConnected(a);
    }, Qt::QueuedConnection);
    return true;
}

void LoopbackSyncTransport::disconnectPeers(const Uuid& a, const Uuid& b) {
    if (!edges_.erase(edgeKey(a, b))) return;
    for (const auto& [device, peer] : {std::make_pair(a, b), std::make_pair(b, a)}) {
        const auto endpoint = endpoints_.find(device);
        if (endpoint == endpoints_.end()) continue;
        auto* manager = endpoint->second.manager;
        QMetaObject::invokeMethod(manager, [manager, peer, generation = manager->sessionGeneration()] {
            if (manager->sessionGeneration() == generation)
                manager->receiveLoopbackPeerDisconnected(peer);
        }, Qt::QueuedConnection);
    }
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
            [manager = recipientIt->second.manager, sender = QPointer<SyncManager>(senderIt->second.manager),
             generation = recipientIt->second.manager->sessionGeneration(),
             senderGeneration = senderIt->second.manager->sessionGeneration(),
             senderId, senderName, type, payload]() {
                if (manager->sessionGeneration() != generation || !sender ||
                    sender->sessionGeneration() != senderGeneration) return;
                manager->receiveLoopbackMessage(senderId, senderName, type, payload);
            },
            Qt::QueuedConnection);
    }
}

std::pair<Uuid, Uuid> LoopbackSyncTransport::edgeKey(const Uuid& a, const Uuid& b) {
    return (b < a) ? std::make_pair(b, a) : std::make_pair(a, b);
}

} // namespace zinc::network
