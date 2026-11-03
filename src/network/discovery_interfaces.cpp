#include "network/discovery_interfaces.hpp"

#include <QNetworkInterface>
#include <algorithm>
#include <iterator>

namespace zinc::network {

std::vector<DiscoveryInterface> select_discovery_interfaces(const std::vector<DiscoveryInterface>& all) {
    std::vector<DiscoveryInterface> selected;
    std::copy_if(all.begin(), all.end(), std::back_inserter(selected), [](const DiscoveryInterface& iface) {
        return iface.up && iface.running && !iface.loopback && !iface.point_to_point &&
               !iface.ipv4.isEmpty() && (iface.can_multicast || !iface.broadcasts.isEmpty());
    });
    return selected;
}

std::vector<DiscoveryInterface> current_discovery_interfaces() {
    const auto all = QNetworkInterface::allInterfaces();
    std::vector<DiscoveryInterface> snapshots;
    snapshots.reserve(static_cast<size_t>(all.size()));
    std::transform(all.begin(), all.end(), std::back_inserter(snapshots), [](const QNetworkInterface& iface) {
        DiscoveryInterface snapshot;
        const auto flags = iface.flags();
        snapshot.index = iface.index();
        snapshot.name = iface.name();
        snapshot.up = flags.testFlag(QNetworkInterface::IsUp);
        snapshot.running = flags.testFlag(QNetworkInterface::IsRunning);
        snapshot.loopback = flags.testFlag(QNetworkInterface::IsLoopBack);
        snapshot.point_to_point = flags.testFlag(QNetworkInterface::IsPointToPoint);
        snapshot.can_multicast = flags.testFlag(QNetworkInterface::CanMulticast);
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
            snapshot.ipv4.append(entry.ip());
            if (!entry.broadcast().isNull()) snapshot.broadcasts.append(entry.broadcast());
        }
        return snapshot;
    });
    return snapshots;
}

} // namespace zinc::network
