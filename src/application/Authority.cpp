#include "application/Authority.hpp"

#include <algorithm>

namespace zinc::application {

Authority chooseAuthority(const QList<EndpointInfo>& endpoints, const QString& preferredRegistration) {
    Authority out;
    if (endpoints.isEmpty()) return out;  // Headless

    int dirty = 0;
    const EndpointInfo* onlyDirty = nullptr;
    for (const auto& e : endpoints) {
        if (e.state == EndpointState::Loading) {
            out.kind = Authority::Kind::Busy;
            out.busyReason = QStringLiteral("loading");
            return out;
        }
        if (e.state == EndpointState::Dirty) {
            ++dirty;
            onlyDirty = &e;
        }
    }
    if (dirty >= 2) {
        out.kind = Authority::Kind::Busy;
        out.busyReason = QStringLiteral("competing-dirty-copies");
        out.copies = dirty;
        return out;
    }
    if (dirty == 1) {
        out.kind = Authority::Kind::Endpoint;
        out.registrationId = onlyDirty->registrationId;
        return out;
    }

    // Rank by (preferred, visible, block mode, earliest); a lower tuple wins.
    const auto rank = [&](const EndpointInfo& e) {
        return std::make_tuple(e.registrationId == preferredRegistration && !preferredRegistration.isEmpty() ? 0 : 1,
                               e.visible ? 0 : 1, e.kind == EndpointKind::Block ? 0 : 1, e.registrationOrder);
    };
    const auto best = std::min_element(endpoints.begin(), endpoints.end(),
                                       [&](const EndpointInfo& a, const EndpointInfo& b) { return rank(a) < rank(b); });
    out.kind = Authority::Kind::Endpoint;
    out.registrationId = best->registrationId;
    return out;
}

} // namespace zinc::application
