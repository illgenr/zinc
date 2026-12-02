#include "ui/application/ApplicationApiHost.hpp"

#include <QDebug>

#include "application/Endpoint.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/ScriptApi.hpp"

namespace zinc::ui {

ApplicationApiHost::ApplicationApiHost(QObject* parent) : QObject(parent) {}
ApplicationApiHost::~ApplicationApiHost() { shutdown(); }

bool ApplicationApiHost::start(int claimTimeoutMs) {
    if (server_) return serving();
    namespace ep = application::endpoint;
    if (qEnvironmentVariable("ZINC_API_DISABLE") == QLatin1String("1")) {
        lastError_ = QStringLiteral("disabled by ZINC_API_DISABLE");
        return false;
    }
    const auto directory = ep::runtimeDirectory();
    if (!ep::preparePrivateDirectory(directory, &lastError_)) return false;
    const auto paths = ep::pathsFor(directory, ep::scopeKey(ep::currentScopeInputs()));
    claim_ = OwnershipClaim::acquire(paths.claimLock, claimTimeoutMs);
    if (!claim_) {
        lastError_ = QStringLiteral("another process holds the storage ownership claim");
        return false;
    }
    ApiServerHooks hooks;
    hooks.context = [this] {
        if (!store_ || !store_->isReady()) {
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
    server_ = std::make_unique<ApiServer>(std::move(hooks));
    if (server_->listen(paths.socket, &lastError_) != ApiServer::ListenResult::Listening) {
        server_.reset();
        claim_.reset();
        return false;
    }
    return true;
}

void ApplicationApiHost::attachStore(DataStore* store) {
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
    } else {
        ScriptApi::setContextProvider({});
    }
}

void ApplicationApiHost::setOpenPageHandler(LiveDocumentRegistry::OpenPageHandler handler) {
    LiveDocumentRegistry::instance().setOpenPageHandler(std::move(handler));
}

void ApplicationApiHost::shutdown() {
    ScriptApi::setContextProvider({});
    if (server_) server_->close();
    server_.reset();
    services_.reset();
    store_ = nullptr;
    claim_.reset();
}

} // namespace zinc::ui
