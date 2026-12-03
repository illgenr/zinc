#include "network/discovery.hpp"
#include "network/udp_discovery_backend.hpp"
#include <QDebug>
#include <QProcessEnvironment>
#include <QPointer>

namespace zinc::network {

DiscoveryService::DiscoveryService(QObject* parent)
    : DiscoveryService(createDiscoveryBackend(), parent)
{}

DiscoveryService::DiscoveryService(std::unique_ptr<DiscoveryBackend> backend, QObject* parent)
    : QObject(parent)
    , backend_(std::move(backend))
{}

DiscoveryService::~DiscoveryService() {
    stopAdvertising();
    stopBrowsing();
}

bool DiscoveryService::startAdvertising(const ServiceInfo& info) {
    if (!backend_) {
        emit error(tr("Discovery backend not available"));
        return false;
    }
    
    auto result = backend_->start_advertising(info);
    if (result.is_err()) {
        emit error(QString::fromStdString(result.unwrap_err().message));
        return false;
    }
    
    advertising_ = true;
    emit advertisingChanged();
    return true;
}

void DiscoveryService::stopAdvertising() {
    if (backend_ && advertising_) {
        backend_->stop_advertising();
        advertising_ = false;
        emit advertisingChanged();
    }
}

bool DiscoveryService::startBrowsing() {
    if (browsing_) return true;
    if (!backend_) {
        emit error(tr("Discovery backend not available"));
        return false;
    }
    
    // Backends can retain callbacks queued before browsing stops or restarts.
    const auto generation = ++browsing_generation_;
    const QPointer<DiscoveryService> service(this);
    backend_->on_peer_discovered = [service, generation](PeerInfo peer) {
        if (!service || !service->browsing_ || service->browsing_generation_ != generation) return;
        service->handlePeerDiscovered(std::move(peer));
    };
    backend_->on_peer_lost = [service, generation](Uuid device_id) {
        if (!service || !service->browsing_ || service->browsing_generation_ != generation) return;
        service->handlePeerLost(device_id);
    };
    backend_->on_peer_updated = [service, generation](PeerInfo peer) {
        if (!service || !service->browsing_ || service->browsing_generation_ != generation) return;
        service->handlePeerUpdated(std::move(peer));
    };
    browsing_ = true;
    auto result = backend_->start_browsing();
    if (!service || browsing_generation_ != generation) return service && service->browsing_;
    if (result.is_err()) {
        stopBrowsing();
        if (!service) return false;
        emit error(QString::fromStdString(result.unwrap_err().message));
        return false;
    }
    
    emit browsingChanged();
    return true;
}

void DiscoveryService::stopBrowsing() {
    if (backend_ && browsing_) {
        ++browsing_generation_;
        browsing_ = false;
        peers_.clear();
        backend_->stop_browsing();
        emit browsingChanged();
        emit peersChanged();
    }
}

std::vector<PeerInfo> DiscoveryService::peers() const {
    return peers_;
}

std::optional<PeerInfo> DiscoveryService::peer(const Uuid& device_id) const {
    auto it = std::find_if(peers_.begin(), peers_.end(),
        [&](const PeerInfo& p) { return p.device_id == device_id; });
    
    if (it != peers_.end()) {
        return *it;
    }
    return std::nullopt;
}

void DiscoveryService::handlePeerDiscovered(PeerInfo peer) {
    // Check if we already have this peer
    auto it = std::find_if(peers_.begin(), peers_.end(),
        [&](const PeerInfo& p) { return p.device_id == peer.device_id; });
    
    if (it == peers_.end()) {
        peers_.push_back(peer);
        const auto generation = browsing_generation_;
        const QPointer<DiscoveryService> service(this);
        emit peerDiscovered(peer);
        if (!service || browsing_generation_ != generation) return;
        emit peersChanged();
    }
}

void DiscoveryService::handlePeerLost(Uuid device_id) {
    auto it = std::find_if(peers_.begin(), peers_.end(),
        [&](const PeerInfo& p) { return p.device_id == device_id; });
    
    if (it != peers_.end()) {
        peers_.erase(it);
        const auto generation = browsing_generation_;
        const QPointer<DiscoveryService> service(this);
        emit peerLost(device_id);
        if (!service || browsing_generation_ != generation) return;
        emit peersChanged();
    }
}

void DiscoveryService::handlePeerUpdated(PeerInfo peer) {
    auto it = std::find_if(peers_.begin(), peers_.end(),
        [&](const PeerInfo& p) { return p.device_id == peer.device_id; });
    
    if (it != peers_.end()) {
        *it = peer;
        emit peerUpdated(peer);
    }
}

// Fallback backend for platforms without native mDNS support
class FallbackDiscoveryBackend : public DiscoveryBackend {
public:
    Result<void, Error> start_advertising(const ServiceInfo&) override {
        return Result<void, Error>::err(
            Error{"mDNS not available on this platform"});
    }
    
    void stop_advertising() override {}
    
    Result<void, Error> start_browsing() override {
        return Result<void, Error>::err(
            Error{"mDNS not available on this platform"});
    }
    
    void stop_browsing() override {}
};

std::unique_ptr<DiscoveryBackend> createDiscoveryBackend() {
    return createDiscoveryBackend({});
}

std::unique_ptr<DiscoveryBackend> createDiscoveryBackend(const QString& preferredBackend) {
    QString backend = preferredBackend.trimmed().toLower();
    if (backend.isEmpty() || backend == QLatin1String("auto")) {
#if QT_CONFIG(processenvironment)
        backend = qEnvironmentVariable("ZINC_DISCOVERY_BACKEND").trimmed().toLower();
#else
        backend.clear();
#endif
    }

    if (backend == QLatin1String("udp")) {
        return std::make_unique<UdpDiscoveryBackend>();
    }

#ifdef Q_OS_ANDROID
    // Prefer UDP to avoid platform-specific Java/JNI glue.
    return std::make_unique<UdpDiscoveryBackend>();
#elif defined(ZINC_HAS_AVAHI)
    // Allow forcing UDP even when Avahi is available.
    if (backend == QLatin1String("mdns") || backend == QLatin1String("avahi")) {
        extern std::unique_ptr<DiscoveryBackend> createAvahiBackend();
        return createAvahiBackend();
    }
    // Will be implemented in platform/linux/avahi_discovery.cpp
    extern std::unique_ptr<DiscoveryBackend> createAvahiBackend();
    return createAvahiBackend();
#else
    return std::make_unique<UdpDiscoveryBackend>();
#endif
}

} // namespace zinc::network
