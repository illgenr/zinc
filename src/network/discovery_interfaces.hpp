#pragma once

#include <QHostAddress>
#include <QList>
#include <QString>
#include <vector>

namespace zinc::network {

// Snapshot of a network interface, decoupled from QNetworkInterface so selection is testable.
struct DiscoveryInterface {
    int index = 0;
    QString name;
    bool up = false;
    bool running = false;
    bool loopback = false;
    bool point_to_point = false;
    bool can_multicast = false;
    QList<QHostAddress> ipv4;
    QList<QHostAddress> broadcasts;
};

// Interfaces that can reach other devices on the local network: up, running, IPv4, not loopback,
// and not point-to-point (cellular on iOS/Android, VPN tunnels). Sending only to the OS default
// interface fails on iOS when cellular holds the default route.
std::vector<DiscoveryInterface> select_discovery_interfaces(const std::vector<DiscoveryInterface>& all);

// Snapshot of QNetworkInterface::allInterfaces().
std::vector<DiscoveryInterface> current_discovery_interfaces();

} // namespace zinc::network
