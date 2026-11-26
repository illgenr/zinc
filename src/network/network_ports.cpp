#include "network/network_ports.hpp"

namespace zinc::network {

std::optional<quint16> parse_port(const QString& text) {
    bool ok = false;
    const auto value = text.trimmed().toUInt(&ok, 10);
    if (!ok || value > 65535) return std::nullopt;
    return static_cast<quint16>(value);
}

quint16 discovery_port() {
    const auto port = parse_port(qEnvironmentVariable("ZINC_DISCOVERY_PORT"));
    return port && *port != 0 ? *port : kDefaultDiscoveryPort;
}

quint16 preferred_sync_port() {
    return parse_port(qEnvironmentVariable("ZINC_SYNC_PORT")).value_or(kDefaultSyncPort);
}

} // namespace zinc::network
