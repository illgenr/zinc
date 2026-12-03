#pragma once

#include <QString>

#include "daemon/DaemonControlProtocol.hpp"

namespace zinc::daemon {

struct ControlCallOutcome {
    enum class Kind {
        NoOwner,
        Response,
        Unavailable,
    };
    Kind kind = Kind::NoOwner;
    ControlResponse response;
    QString reason;
    QString error;
};

[[nodiscard]] ControlCallOutcome callControl(const QString& socketPath,
                                             const ControlRequest& request,
                                             int timeoutMs = 10000);

} // namespace zinc::daemon
