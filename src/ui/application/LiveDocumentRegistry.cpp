#include "ui/application/LiveDocumentRegistry.hpp"

#include <QLoggingCategory>
#include <QUuid>

#include <algorithm>

namespace zinc::ui {

LiveDocumentRegistry& LiveDocumentRegistry::instance() {
    static LiveDocumentRegistry registry;
    return registry;
}

LiveDocumentRegistry::Registration LiveDocumentRegistry::registerEndpoint(LiveDocumentEndpoint* endpoint) {
    Registration reg;
    if (!endpoint) return reg;
    reg.id = QUuid::createUuid().toString(QUuid::Id128).left(12);
    reg.order = nextOrder_++;
    endpoints_.push_back(Entry{endpoint, reg.id, reg.order});
    const auto pageId = endpoint->info().pageId;
    if (claims_.contains(pageId)) {
        ++claimViolations_;
        qWarning("LiveDocumentRegistry: an editor registered for page %s during a headless edit", qPrintable(pageId));
    }
    emit changed(pageId);
    return reg;
}

void LiveDocumentRegistry::unregisterEndpoint(LiveDocumentEndpoint* endpoint) {
    const auto it = std::find_if(endpoints_.begin(), endpoints_.end(), [&](const Entry& e) { return e.endpoint == endpoint; });
    if (it == endpoints_.end()) return;
    endpoints_.erase(it);
    emit changed(QString());
}

void LiveDocumentRegistry::clear() {
    endpoints_.clear();
    emit changed(QString());
}

QList<LiveDocumentEndpoint*> LiveDocumentRegistry::endpointsFor(const QString& pageId) const {
    QList<LiveDocumentEndpoint*> out;
    for (const auto& e : endpoints_) {
        if (e.endpoint && e.endpoint->info().pageId == pageId) out.append(e.endpoint);
    }
    return out;
}

LiveDocumentEndpoint* LiveDocumentRegistry::find(const QString& registrationId) const {
    for (const auto& e : endpoints_) {
        if (e.endpoint && e.id == registrationId) return e.endpoint;
    }
    return nullptr;
}

LiveDocumentRegistry::HeadlessClaim::HeadlessClaim(LiveDocumentRegistry* registry, QString pageId)
    : registry_(registry), pageId_(std::move(pageId)) {
    if (registry_) registry_->claims_.insert(pageId_);
}

LiveDocumentRegistry::HeadlessClaim::HeadlessClaim(HeadlessClaim&& other) noexcept
    : registry_(std::move(other.registry_)), pageId_(std::move(other.pageId_)) {
    other.registry_ = nullptr;
}

LiveDocumentRegistry::HeadlessClaim& LiveDocumentRegistry::HeadlessClaim::operator=(HeadlessClaim&& other) noexcept {
    if (this != &other) {
        release();
        registry_ = std::move(other.registry_);
        pageId_ = std::move(other.pageId_);
        other.registry_ = nullptr;
    }
    return *this;
}

LiveDocumentRegistry::HeadlessClaim::~HeadlessClaim() { release(); }

void LiveDocumentRegistry::HeadlessClaim::release() {
    if (registry_) registry_->claims_.remove(pageId_);
    registry_ = nullptr;
}

LiveDocumentRegistry::HeadlessClaim LiveDocumentRegistry::claimHeadless(const QString& pageId) {
    return HeadlessClaim(this, pageId);
}

} // namespace zinc::ui
