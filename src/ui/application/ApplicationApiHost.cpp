#include "ui/application/ApplicationApiHost.hpp"

#include <QDebug>
#include <QUrl>

#include "application/Endpoint.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/ScriptApi.hpp"

namespace zinc::ui {

ApplicationApiHost::ApplicationApiHost(QObject* parent) : QObject(parent) {}
ApplicationApiHost::~ApplicationApiHost() { shutdown(); }

ApiServerHooks ApplicationApiHost::makeHooks() const {
    ApiServerHooks hooks;
    hooks.context = [this] {
        if (!store_ || !store_->isReady() || !services_) {
            return unavailableContext(store_ ? QStringLiteral("none-open") : QStringLiteral("starting"),
                                      QStringLiteral("No workspace is open. Open a workspace in Zinc or use --db for compatibility storage.")); // i18n-ignore: API protocol text stays English
        }
        return services_->context(false);
    };
    hooks.workspaceToken = [this]() -> QString {
        if (!store_ || !store_->isReady() || !services_) return {};
        const auto ctx = services_->context(false);
        return ctx.services.workspace ? ctx.services.workspace->token() : QString();
    };
    return hooks;
}

void ApplicationApiHost::syncWorkspaceAlias() {
    if (!serviceHost_.serving()) {
        serviceHost_.detachAlias(QStringLiteral("switched"));
        return;
    }
    const QString workspacePath = store_ ? store_->workspaceFolder().toLocalFile() : QString();
    if (!store_ || !store_->isReady() || !store_->workspaceMode() || workspacePath.isEmpty()) {
        serviceHost_.detachAlias(QStringLiteral("switched"));
        return;
    }
    namespace ep = application::endpoint;
    const auto current = ep::currentScopeInputs();
    ep::ScopeInputs workspaceInputs;
    workspaceInputs.user = current.user;
    workspaceInputs.workspacePath = workspacePath;
    const QString workspaceKey = ep::scopeKey(workspaceInputs);
    QString aliasError;
    if (!serviceHost_.attachAlias(workspaceKey, serviceHost_.runtimeDirectory(), makeHooks(), &aliasError)) {
        qWarning().noquote() << "Zinc: workspace API alias not served:" << aliasError;
    }
}

bool ApplicationApiHost::start(int claimTimeoutMs) {
    if (serviceHost_.serving()) return true;
    namespace ep = application::endpoint;
    if (ep::hasConflictingSelectors(ep::currentScopeInputs(), &lastError_)) return false;
    ApplicationApiServiceHost::StartOptions options;
    options.claimTimeoutMs = claimTimeoutMs;
    options.respectDisableEnv = true;
    if (!serviceHost_.start(options, makeHooks(), &lastError_)) return false;
    lastError_.clear();
    syncWorkspaceAlias();
    return true;
}

void ApplicationApiHost::attachStore(DataStore* store) {
    QObject::disconnect(storeChangedConnection_);
    storeChangedConnection_ = {};
    store_ = store;
    services_ = store ? std::make_unique<DataStoreServices>(*store, &LiveDocumentRegistry::instance()) : nullptr;
    // Scheme cells call the same service in process (no IPC), whether or not the endpoint is served.
    if (store_) {
        ScriptApi::setContextProvider([this] {
            if (!store_ || !store_->isReady() || !services_) {
                return unavailableContext(QStringLiteral("none-open"), QStringLiteral("No workspace is open.")); // i18n-ignore: API protocol text
            }
            return services_->context(false);
        });
        storeChangedConnection_ = connect(store_, &DataStore::databasePathChanged, this, [this] {
            serviceHost_.revokeQueued(QStringLiteral("switched"));
            syncWorkspaceAlias();
        });
    } else {
        ScriptApi::setContextProvider({});
    }
    syncWorkspaceAlias();
}

void ApplicationApiHost::setOpenPageHandler(LiveDocumentRegistry::OpenPageHandler handler) {
    LiveDocumentRegistry::instance().setOpenPageHandler(std::move(handler));
}

void ApplicationApiHost::shutdown() {
    QObject::disconnect(storeChangedConnection_);
    storeChangedConnection_ = {};
    ScriptApi::setContextProvider({});
    serviceHost_.shutdown(QStringLiteral("shutdown"));
    services_.reset();
    store_ = nullptr;
}

} // namespace zinc::ui
