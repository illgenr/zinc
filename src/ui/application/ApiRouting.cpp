#include "ui/application/ApiRouting.hpp"

#include <QElapsedTimer>
#include <QThread>

#include "application/Endpoint.hpp"
#include "application/Operations.hpp"
#include "ui/application/ApiClient.hpp"

namespace zinc::ui {

namespace {

namespace ep = application::endpoint;

application::ResponseEnvelope unavailableResponse(const application::ParsedRequest& request, const QString& reason,
                                                   const QString& message, const QString& detail, bool mayHaveRun) {
    application::ResponseEnvelope r;
    r.id = request.id;
    r.ok = false;
    r.error = application::makeError(application::ErrorCode::WorkspaceUnavailable, message,
                                     QJsonObject{{QStringLiteral("reason"), reason},
                                                 {QStringLiteral("detail"), detail},
                                                 {QStringLiteral("outcome"), mayHaveRun ? QStringLiteral("unknown") : QStringLiteral("none")}});
    return r;
}

bool methodMutates(const QString& method) {
    static const auto registry = application::makeStandardRegistry();
    const auto* op = registry.find(method);
    return op ? op->mutates : true;  // an unknown method is assumed to mutate
}

} // namespace

RoutingOptions routingOptionsFromEnvironment() {
    RoutingOptions o;
    o.disabled = qEnvironmentVariable("ZINC_API_DISABLE") == QLatin1String("1");
    bool ok = false;
    const int fromEnv = qEnvironmentVariable("ZINC_API_CLAIM_TIMEOUT_MS").toInt(&ok);
    if (ok && fromEnv >= 0) o.claimTimeoutMs = fromEnv;
    const auto inputs = ep::currentScopeInputs();
    o.conflictingSelectors = ep::hasConflictingSelectors(inputs, &o.selectorError);
    o.key = ep::scopeKey(inputs);
    o.directory = ep::runtimeDirectory();
    return o;
}

RoutedOutcome routeRequest(const application::ParsedRequest& request, const RoutingOptions& options) {
    RoutedOutcome out;
    if (options.conflictingSelectors) {
        out.kind = RoutedOutcome::Kind::Unavailable;
        out.response = unavailableResponse(
            request, QStringLiteral("conflicting-selectors"),
            options.selectorError.isEmpty()
                ? QStringLiteral("Conflicting workspace and database selectors") // i18n-ignore: API protocol text stays English
                : options.selectorError,
            {}, false);
        return out;
    }
    if (options.disabled) {
        out.kind = RoutedOutcome::Kind::Headless;
        return out;
    }
    QString dirError;
    if (!ep::preparePrivateDirectory(options.directory, &dirError)) {
        // No private directory: no instance of this user could have published an endpoint here, so the
        // storage's own lock (workspace lock) is the only protection. Headless proceeds unclaimed.
        out.kind = RoutedOutcome::Kind::Headless;
        return out;
    }
    const auto paths = ep::pathsFor(options.directory, options.key);
    const auto frameBytes = application::serializeRequest(request);
    const int exchangeMs = options.exchangeTimeoutMs > 0 ? options.exchangeTimeoutMs : defaultClientTimeoutMs();

    QElapsedTimer clock;
    clock.start();
    for (;;) {
        // 1. An owner answering on the endpoint executes the request.
        if (ownerAnswers(paths.socket)) {
            const auto outcome = callOwner(paths.socket, frameBytes, exchangeMs);
            switch (outcome.kind) {
            case ClientOutcome::Kind::Response:
                out.kind = RoutedOutcome::Kind::Remote;
                out.response = *outcome.response;
                return out;
            case ClientOutcome::Kind::Unavailable: {
                const bool mayHaveRun = outcome.requestSent && methodMutates(request.method);
                out.kind = RoutedOutcome::Kind::Unavailable;
                out.response = unavailableResponse(
                    request, outcome.reason,
                    QStringLiteral("The running Zinc did not complete the request (%1)").arg(outcome.reason), // i18n-ignore: API protocol text stays English
                    outcome.detail, mayHaveRun);
                return out;
            }
            case ClientOutcome::Kind::NoOwner:
                break;  // it went away between the probe and the connect; nothing was sent: look again
            }
        }
        // 2. No owner: take the claim. Holding it makes this process the only writer, and a GUI that
        // starts meanwhile waits for it (or, if it already holds it, we wait for its endpoint below).
        if (auto claim = OwnershipClaim::acquire(paths.claimLock, 0)) {
            out.kind = RoutedOutcome::Kind::Headless;
            out.claim = std::move(claim);
            return out;
        }
        // 3. Someone holds the claim but is not answering yet: a GUI that is starting, one that is
        // shutting down, or another headless command. Wait a bounded time, then give up (never write).
        if (clock.elapsed() >= options.claimTimeoutMs) {
            out.kind = RoutedOutcome::Kind::Unavailable;
            out.response = unavailableResponse(
                request, QStringLiteral("locked"),
                QStringLiteral("The workspace is in use by another Zinc process that is not answering; try again"), // i18n-ignore: API protocol text stays English
                QString(), false);
            return out;
        }
        QThread::msleep(50);
    }
}

} // namespace zinc::ui
