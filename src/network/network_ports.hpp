#pragma once

#include <QString>
#include <QtGlobal>
#include <optional>

namespace zinc::network {

// Well-known ports. Peers find each other on the discovery port, so every device must agree on it.
inline constexpr quint16 kDefaultDiscoveryPort = 47777;
// Preferred TCP sync port; the sync server falls back to an ephemeral port when it is taken.
inline constexpr quint16 kDefaultSyncPort = 47888;

// Parses a decimal port number (0-65535, surrounding whitespace allowed).
std::optional<quint16> parse_port(const QString& text);

// UDP discovery port: ZINC_DISCOVERY_PORT when it holds a nonzero port, else kDefaultDiscoveryPort.
// Lets tests and side-by-side development instances stay off the real network's discovery traffic.
quint16 discovery_port();

// Preferred TCP sync port: ZINC_SYNC_PORT when it holds a port (0 = ephemeral), else kDefaultSyncPort.
quint16 preferred_sync_port();

} // namespace zinc::network
