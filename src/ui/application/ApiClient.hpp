#pragma once

// Blocking client of the local IPC transport (docs/application-api.md section 8a), for command line
// adapters that have no event loop. A client NEVER decides to open storage itself after a failure:
// the outcome says whether an owner exists, and only `NoOwner` (nothing listening, nothing sent)
// permits the caller to look for headless ownership.

#include <QByteArray>
#include <QString>

#include <optional>

#include "application/Envelope.hpp"

namespace zinc::ui {

struct ClientOutcome {
    enum class Kind {
        NoOwner,      // nothing is listening (no socket, or a stale one refused): nothing was sent
        Response,      // the owner answered
        Unavailable,   // an owner may exist but did not complete the exchange; the request may or may not have run
    };
    Kind kind = Kind::NoOwner;
    std::optional<application::ResponseEnvelope> response;  // Response
    QString reason;   // Unavailable: timeout | protocol-mismatch | disconnected | access-denied | connect-failed | too-large
    QString detail;
    bool requestSent = false;  // Unavailable: bytes of the request reached the socket
};

// True when something accepts connections on `socketName` (no request is sent).
[[nodiscard]] bool ownerAnswers(const QString& socketName, int timeoutMs = 300);

// Sends one request frame (`requestJson` is the envelope) and waits for its response. `timeoutMs` bounds
// the whole exchange. A reply with a different id, an undecodable reply or another wire version is
// Unavailable("protocol-mismatch"), never a result.
[[nodiscard]] ClientOutcome callOwner(const QString& socketName, const QByteArray& requestJson, int timeoutMs);

// Default exchange limit: the server's request timeout plus a margin (ZINC_API_CLIENT_TIMEOUT_MS overrides, for tests).
[[nodiscard]] int defaultClientTimeoutMs();

} // namespace zinc::ui
