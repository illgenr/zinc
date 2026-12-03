#include "ui/application/ApplicationApiServiceHost.hpp"

#include "application/Endpoint.hpp"

namespace zinc::ui {

ApplicationApiServiceHost::ApplicationApiServiceHost(QObject* parent) : QObject(parent) {}

ApplicationApiServiceHost::~ApplicationApiServiceHost() {
    shutdown();
}

bool ApplicationApiServiceHost::start(const StartOptions& options, ApiServerHooks hooks, QString* error) {
    if (primary_.server) {
        if (error && !serving()) *error = lastError_;
        return serving();
    }
    if (options.respectDisableEnv && qEnvironmentVariable("ZINC_API_DISABLE") == QLatin1String("1")) {
        lastError_ = QStringLiteral("disabled by ZINC_API_DISABLE"); // i18n-ignore: internal API host status
        if (error) *error = lastError_;
        return false;
    }
    namespace ep = application::endpoint;
    const QString directory = options.runtimeDirectory.isEmpty() ? ep::runtimeDirectory() : options.runtimeDirectory;
    if (!ep::preparePrivateDirectory(directory, &lastError_)) {
        if (error) *error = lastError_;
        return false;
    }
    const QString key = options.scopeKey.isEmpty() ? ep::scopeKey(ep::currentScopeInputs()) : options.scopeKey;
    const auto paths = ep::pathsFor(directory, key);
    auto claim = OwnershipClaim::acquire(paths.claimLock, options.claimTimeoutMs);
    if (!claim) {
        lastError_ = QStringLiteral("another process holds the storage ownership claim"); // i18n-ignore: internal API host status
        if (error) *error = lastError_;
        return false;
    }
    auto server = std::make_unique<ApiServer>(std::move(hooks), options.serverOptions);
    if (server->listen(paths.socket, &lastError_) != ApiServer::ListenResult::Listening) {
        server.reset();
        claim.reset();
        if (error) *error = lastError_;
        return false;
    }
    lastError_.clear();
    if (error) error->clear();
    serverOptions_ = options.serverOptions;
    primary_ = EndpointBinding{std::move(claim), std::move(server), paths.socket, key, directory};
    return true;
}

bool ApplicationApiServiceHost::attachAlias(const QString& scopeKey, const QString& runtimeDirectory,
                                            ApiServerHooks hooks, QString* error) {
    detachAlias();
    if (scopeKey.isEmpty() || scopeKey == primary_.scopeKey) {
        if (error) error->clear();
        return true;
    }
    namespace ep = application::endpoint;
    const QString directory = runtimeDirectory.isEmpty()
        ? (primary_.directory.isEmpty() ? ep::runtimeDirectory() : primary_.directory)
        : runtimeDirectory;
    QString aliasError;
    if (!ep::preparePrivateDirectory(directory, &aliasError)) {
        if (error) *error = aliasError;
        return false;
    }
    const auto paths = ep::pathsFor(directory, scopeKey);
    auto claim = OwnershipClaim::acquire(paths.claimLock, 0);
    if (!claim) {
        if (error) *error = QStringLiteral("another process holds the storage ownership claim"); // i18n-ignore: internal API host status
        return false;
    }
    auto server = std::make_unique<ApiServer>(std::move(hooks), serverOptions_);
    if (server->listen(paths.socket, &aliasError) != ApiServer::ListenResult::Listening) {
        if (error) *error = aliasError;
        return false;
    }
    if (error) error->clear();
    alias_ = EndpointBinding{std::move(claim), std::move(server), paths.socket, scopeKey, directory};
    return true;
}

void ApplicationApiServiceHost::detachAlias(const QString& reason) {
    if (alias_.server) alias_.server->close(reason);
    alias_.server.reset();
    alias_.claim.reset();
    alias_.socketPath.clear();
    alias_.scopeKey.clear();
    alias_.directory.clear();
}

void ApplicationApiServiceHost::revokeQueued(const QString& reason) {
    if (primary_.server) primary_.server->revokeQueued(reason);
    if (alias_.server) alias_.server->revokeQueued(reason);
}

void ApplicationApiServiceHost::shutdown(const QString& reason) {
    detachAlias(reason);
    if (primary_.server) primary_.server->close(reason);
    primary_.server.reset();
    primary_.claim.reset();
    primary_.socketPath.clear();
    primary_.scopeKey.clear();
    primary_.directory.clear();
}

} // namespace zinc::ui
