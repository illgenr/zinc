#pragma once

// Decides which process executes a command line request (docs/application-api.md section 8a):
// the instance that owns the storage (via IPC), or this process headlessly after taking the
// ownership claim. It never opens a second writer: when an owner may exist but does not answer, the
// outcome is workspace-unavailable.

#include <QString>

#include <memory>

#include "application/Envelope.hpp"
#include "ui/application/OwnershipClaim.hpp"

namespace zinc::ui {

struct RoutingOptions {
    QString directory;     // private runtime directory
    QString key;           // storage instance scope key
    int claimTimeoutMs = 5000;  // how long to wait for an owner that is starting or a peer headless command
    int exchangeTimeoutMs = 0;  // 0: defaultClientTimeoutMs()
    bool disabled = false;      // ZINC_API_DISABLE=1: no owner is looked for and no claim is taken
    bool conflictingSelectors = false;
    QString selectorError;
    QString error;              // runtime directory problems (headless proceeds without a claim)
};

// Options for this process: scope from the environment (ZINC_WORKSPACE_PATH, ZINC_DB_PATH,
// ZINC_ATTACHMENTS_DIR, profile), ZINC_API_RUNTIME_DIR, ZINC_API_DISABLE, ZINC_API_CLAIM_TIMEOUT_MS.
[[nodiscard]] RoutingOptions routingOptionsFromEnvironment();

struct RoutedOutcome {
    enum class Kind {
        Remote,       // the owning instance executed it: `response`
        Headless,     // no owner: the caller executes it; `claim` stays held until the caller is done
        Unavailable,  // workspace-unavailable (never executed here): `response`
    };
    Kind kind = Kind::Unavailable;
    application::ResponseEnvelope response;
    std::unique_ptr<OwnershipClaim> claim;
};

[[nodiscard]] RoutedOutcome routeRequest(const application::ParsedRequest& request, const RoutingOptions& options);

} // namespace zinc::ui
