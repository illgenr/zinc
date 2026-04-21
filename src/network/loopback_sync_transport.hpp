#pragma once

#include "core/types.hpp"
#include "network/transport.hpp"

#include <QObject>
#include <map>
#include <set>
#include <vector>

namespace zinc::network {

class SyncManager;

class LoopbackSyncTransport final : public QObject {
    Q_OBJECT

public:
    explicit LoopbackSyncTransport(QObject* parent = nullptr);

    void attach(const Uuid& deviceId, const QString& deviceName, SyncManager* manager);
    void detach(const Uuid& deviceId);
    bool connectPeers(const Uuid& a, const Uuid& b);
    void disconnectPeers(const Uuid& a, const Uuid& b);
    bool isConnected(const Uuid& a, const Uuid& b) const;
    int connectedPeerCount(const Uuid& deviceId) const;
    void send(const Uuid& senderId, MessageType type, const std::vector<uint8_t>& payload);

private:
    struct Endpoint {
        QString device_name;
        SyncManager* manager = nullptr;
    };

    static std::pair<Uuid, Uuid> edgeKey(const Uuid& a, const Uuid& b);

    std::map<Uuid, Endpoint> endpoints_;
    std::set<std::pair<Uuid, Uuid>> edges_;
};

} // namespace zinc::network
