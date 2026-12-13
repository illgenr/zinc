#include "daemon/DaemonApplication.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QUrl>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

#include "application/Endpoint.hpp"
#include "crypto/keys.hpp"
#include "daemon/AutoExportManager.hpp"
#include "daemon/DaemonControlServer.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"
#include "ui/controllers/SyncController.hpp"
#include "ui/controllers/ShareContactService.hpp"
#include "ui/controllers/SyncServicePolicy.hpp"

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace zinc::daemon {
namespace {

ControlResponse okResponse(QJsonObject result) {
    ControlResponse r;
    r.version = kControlProtocolVersion;
    r.ok = true;
    r.result = std::move(result);
    return r;
}

ControlResponse errorResponse(const QString& code, const QString& message) {
    ControlResponse r;
    r.version = kControlProtocolVersion;
    r.ok = false;
    r.errorCode = code;
    r.errorMessage = message;
    return r;
}

bool readStrictPort(const QJsonObject& params, int* out) {
    const QJsonValue v = params.value(QStringLiteral("port"));
    if (!v.isDouble()) {
        return false;
    }
    const double raw = v.toDouble();
    if (!std::isfinite(raw) || std::floor(raw) != raw) {
        return false;
    }
    const int port = static_cast<int>(raw);
    if (port <= 0 || port > 65535) {
        return false;
    }
    *out = port;
    return true;
}

bool existsOrSymlink(const QString& path) {
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

enum class ImplicitWorkspaceAction {
    OpenExisting,
    InitializeOrResume,
    Invalid,
};

ImplicitWorkspaceAction inspectImplicitWorkspace(const QString& rootPath, QString* error) {
    const QDir root(rootPath);
    const bool hasMetadata = existsOrSymlink(root.filePath(QStringLiteral(".zinc/workspace.json")));
    const bool hasDatabase = existsOrSymlink(root.filePath(QStringLiteral(".zinc/zinc.db")));
    if (hasMetadata && hasDatabase) {
        return ImplicitWorkspaceAction::OpenExisting;
    }
    if (hasMetadata && !hasDatabase) {
        return ImplicitWorkspaceAction::InitializeOrResume;
    }
    if (!hasMetadata && hasDatabase) {
        if (error) {
            *error = QStringLiteral("Invalid workspace directory (database exists without metadata): %1").arg(rootPath);
        }
        return ImplicitWorkspaceAction::Invalid;
    }
    const QStringList entries = root.entryList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QString& entry : entries) {
        if (entry == QLatin1String(".zinc-workspace.lock")) {
            continue;
        }
        if (error) {
            *error = QStringLiteral("Default workspace directory is not empty and not a Zinc workspace: %1").arg(rootPath);
        }
        return ImplicitWorkspaceAction::Invalid;
    }
    return ImplicitWorkspaceAction::InitializeOrResume;
}

} // namespace

QString DaemonApplication::stateName(LifecycleState state) {
    switch (state) {
    case LifecycleState::Starting: return QStringLiteral("starting");
    case LifecycleState::Ready: return QStringLiteral("ready");
    case LifecycleState::Stopping: return QStringLiteral("stopping");
    case LifecycleState::Failed: return QStringLiteral("failed");
    }
    return QStringLiteral("failed");
}

DaemonApplication::DaemonApplication(DaemonConfig config, QObject* parent)
    : QObject(parent)
    , config_(std::move(config))
{
}

DaemonApplication::~DaemonApplication() {
    teardown(QStringLiteral("destroyed"));
}

bool DaemonApplication::start(QString* errorMessage, int* exitCode) {
    const auto failStart = [&](const QString& message, int code) {
        state_ = LifecycleState::Failed;
        exitCode_ = code;
        teardown(QStringLiteral("startup-failed"));
        if (errorMessage) *errorMessage = message;
        if (exitCode) *exitCode = code;
        return false;
    };

    namespace ep = zinc::application::endpoint;
    if (config_.usedDefaultWorkspace) {
        QString wsDirErr;
        if (!ep::preparePrivateDirectory(config_.workspace, &wsDirErr)) {
            return failStart(wsDirErr, kExitStartupError);
        }
        canonicalWorkspace_ = ep::canonicalWorkspacePath(config_.workspace);
    } else {
        canonicalWorkspace_ = ep::canonicalWorkspacePath(config_.workspace);
        const QFileInfo wsInfo(canonicalWorkspace_);
        if (!wsInfo.exists() || !wsInfo.isDir()) {
            return failStart(QStringLiteral("Workspace directory does not exist: %1").arg(canonicalWorkspace_),
                             kExitStartupError);
        }
    }

    const auto cryptoResult = zinc::crypto::init();
    if (cryptoResult.is_err()) {
        return failStart(QString::fromStdString(cryptoResult.unwrap_err().message), kExitStartupError);
    }

    QString runtimeErr;
    if (!ep::preparePrivateDirectory(config_.runtimeDir, &runtimeErr)) {
        return failStart(runtimeErr, kExitStartupError);
    }

    const auto cur = ep::currentScopeInputs();
    ep::ScopeInputs scopeIn;
    scopeIn.user = cur.user;
    scopeIn.workspacePath = canonicalWorkspace_;
    scopeKey_ = ep::scopeKey(scopeIn);

    zinc::ui::ApplicationApiServiceHost::StartOptions hostOptions;
    hostOptions.scopeKey = scopeKey_;
    hostOptions.runtimeDirectory = config_.runtimeDir;
    hostOptions.claimTimeoutMs = 0;
    hostOptions.respectDisableEnv = false;

    zinc::ui::ApiServerHooks hooks;
    hooks.context = [this]() {
        if (state_ == LifecycleState::Stopping) {
            return zinc::ui::unavailableContext(
                QStringLiteral("shutting-down"),
                QStringLiteral("Zinc daemon is shutting down"));
        }
        if (!store_ || !store_->isReady() || !services_) {
            return zinc::ui::unavailableContext(
                QStringLiteral("starting"),
                QStringLiteral("Zinc daemon is starting"));
        }
        return services_->context(false);
    };
    hooks.workspaceToken = [this]() {
        return (store_ && store_->isReady()) ? store_->workspaceStorageId() : QString();
    };

    QString hostErr;
    if (!apiHost_.start(hostOptions, std::move(hooks), &hostErr)) {
        return failStart(QStringLiteral("Failed to start application API host: %1").arg(hostErr),
                         kExitStartupError);
    }

    const auto controlPaths = ep::controlPathsFor(config_.runtimeDir, scopeKey_);
    controlSocketPath_ = controlPaths.socket;
    controlServer_ = std::make_unique<DaemonControlServer>(
        [this](const ControlRequest& req) { return handleControlCommand(req); },
        this);
    QString ctrlErr;
    if (controlServer_->listen(controlSocketPath_, &ctrlErr) != DaemonControlServer::ListenResult::Listening) {
        return failStart(QStringLiteral("Failed to start control server: %1").arg(ctrlErr),
                         kExitStartupError);
    }

    store_ = std::make_unique<zinc::ui::DataStore>();
    QString storeErr;
    const auto openErrConn = connect(store_.get(), &zinc::ui::DataStore::error, this,
        [&storeErr](const QString& message) {
            if (storeErr.isEmpty()) {
                storeErr = message;
            }
            qWarning() << "DataStore error:" << message;
        });

    bool opened = false;
    if (!config_.usedDefaultWorkspace) {
        opened = store_->openExistingWorkspaceDirectory(QUrl::fromLocalFile(canonicalWorkspace_))
            && store_->isReady();
    } else {
        QString inspectErr;
        const auto action = inspectImplicitWorkspace(canonicalWorkspace_, &inspectErr);
        if (action == ImplicitWorkspaceAction::Invalid) {
            disconnect(openErrConn);
            return failStart(inspectErr, kExitStartupError);
        }
        if (action == ImplicitWorkspaceAction::OpenExisting) {
            opened = store_->openExistingWorkspaceDirectory(QUrl::fromLocalFile(canonicalWorkspace_))
                && store_->isReady();
        } else {
            opened = store_->openWorkspaceDirectory(QUrl::fromLocalFile(canonicalWorkspace_))
                && store_->isReady();
        }
    }
    disconnect(openErrConn);
    if (!opened) {
        return failStart(storeErr.isEmpty()
                             ? QStringLiteral("Failed to open existing workspace: %1").arg(canonicalWorkspace_)
                             : storeErr,
                         kExitStartupError);
    }

    connect(store_.get(), &zinc::ui::DataStore::error, this, [](const QString& message) {
        qWarning() << "DataStore error:" << message;
    });

    services_ = std::make_unique<zinc::ui::DataStoreServices>(*store_, nullptr);

    if (config_.sync.enabled) {
        if (!QDir().mkpath(config_.stateDir)) {
            return failStart(QStringLiteral("Failed to create state directory: %1").arg(config_.stateDir),
                             kExitStartupError);
        }
#ifdef Q_OS_UNIX
        ::chmod(QFile::encodeName(config_.stateDir).constData(), 0700);
#endif
        syncController_ = std::make_unique<zinc::ui::SyncController>(store_.get(), this);
        syncController_->setIdentitySettingsPath(QDir(config_.stateDir).filePath(QStringLiteral("identity.ini")));
        syncPolicy_ = std::make_unique<zinc::ui::SyncServicePolicy>(
            store_.get(), syncController_.get(), config_.sync, this);
        QString syncErr;
        if (!syncPolicy_->start(&syncErr)) {
            return failStart(syncErr.isEmpty() ? QStringLiteral("Failed to start sync service") : syncErr,
                             kExitStartupError);
        }
    }

    autoExportManager_ = std::make_unique<AutoExportManager>(
        store_.get(), canonicalWorkspace_, config_.stateDir, config_.runtimeDir, config_.autoExports, this);
    autoExportManager_->start();

    state_ = LifecycleState::Ready;
    exitCode_ = kExitOk;
    uptime_.start();
    if (errorMessage) errorMessage->clear();
    if (exitCode) *exitCode = kExitOk;
    return true;
}

ControlResponse DaemonApplication::handleShareCommand(const ControlRequest& request) {
    const QString& cmd = request.command;
    if (!config_.sync.enabled || !syncPolicy_) {
        return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
    }
    if (!store_ || !store_->isReady()) {
        return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Workspace is not ready"));
    }
    const auto param = [&request](const char* key) {
        return request.params.value(QLatin1String(key)).toString().trimmed();
    };

    if (cmd == QLatin1String("share.contacts")) {
        return okResponse(QJsonObject{
            {QStringLiteral("userName"), syncPolicy_->shareUserName()},
            {QStringLiteral("contacts"), QJsonArray::fromVariantList(syncPolicy_->listShareContacts())},
            {QStringLiteral("outgoingRequests"),
             QJsonArray::fromVariantList(syncPolicy_->listOutgoingShareRequests())},
        });
    }

    if (cmd == QLatin1String("share.request")) {
        const QString host = param("host");
        int port = 0;
        if (host.isEmpty() || !readStrictPort(request.params, &port)) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("share.request requires 'host' and valid 'port' (1..65535)"));
        }
        QString err;
        const auto channelId = syncPolicy_->requestShare(host, port, param("deviceId"), &err);
        if (channelId.isEmpty()) {
            return errorResponse(QStringLiteral("sync-error"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("requested"), true},
            {QStringLiteral("host"), host},
            {QStringLiteral("port"), port},
            {QStringLiteral("shareChannelId"), channelId},
        });
    }

    const QString contactId = param("contactId");
    if (cmd == QLatin1String("share.grants")) {
        QJsonArray grants;
        for (const auto& entry : store_->getOutgoingShareGrants()) {
            const auto map = entry.toMap();
            if (contactId.isEmpty() || map.value(QStringLiteral("contactId")).toString() == contactId) {
                grants.append(QJsonObject::fromVariantMap(map));
            }
        }
        return okResponse(QJsonObject{{QStringLiteral("grants"), grants}});
    }

    if (contactId.isEmpty()) {
        return errorResponse(QStringLiteral("invalid-arguments"),
                             QStringLiteral("%1 requires 'contactId'").arg(cmd));
    }

    if (cmd == QLatin1String("share.remove")) {
        QString err;
        if (!syncPolicy_->removeShareContact(contactId, &err)) {
            return errorResponse(QStringLiteral("not-found"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("removed"), true},
            {QStringLiteral("contactId"), contactId},
        });
    }

    if (cmd != QLatin1String("share.grant") && cmd != QLatin1String("share.revoke")) {
        return errorResponse(QStringLiteral("unknown-command"),
                             QStringLiteral("Unknown command: %1").arg(cmd));
    }

    if (!syncPolicy_->shareService() || !syncPolicy_->shareService()->contact(contactId)) {
        return errorResponse(QStringLiteral("not-found"), QStringLiteral("No shared contact %1").arg(contactId));
    }
    const QString notebookSelector = param("notebook");
    const QString pageId = param("pageId");
    if (notebookSelector.isEmpty() == pageId.isEmpty()) {
        return errorResponse(QStringLiteral("invalid-arguments"),
                             QStringLiteral("%1 requires exactly one of 'notebook' or 'pageId'").arg(cmd));
    }
    QString notebookId;
    if (!notebookSelector.isEmpty()) {
        QString err;
        if (resolveNotebookSelector(store_.get(), notebookSelector, &notebookId, &err)
            != NotebookResolveState::Found) {
            return errorResponse(QStringLiteral("not-found"), err);
        }
    } else if (store_->getPage(pageId).isEmpty()) {
        return errorResponse(QStringLiteral("not-found"), QStringLiteral("Page '%1' not found").arg(pageId));
    }

    QJsonObject result{
        {QStringLiteral("contactId"), contactId},
        {QStringLiteral("kind"), notebookId.isEmpty() ? QStringLiteral("page") : QStringLiteral("notebook")},
        {QStringLiteral("id"), notebookId.isEmpty() ? pageId : notebookId},
    };

    if (cmd == QLatin1String("share.revoke")) {
        if (notebookId.isEmpty()) {
            store_->revokePageShareAccess(pageId, contactId);
        } else {
            store_->revokeNotebookShareAccess(notebookId, contactId);
        }
        result.insert(QStringLiteral("revoked"), true);
        return okResponse(result);
    }

    const QString mode = param("mode").isEmpty() ? QStringLiteral("view") : param("mode").toLower();
    if (mode != QLatin1String("view") && mode != QLatin1String("edit")) {
        return errorResponse(QStringLiteral("invalid-arguments"),
                             QStringLiteral("share.grant 'mode' must be 'view' or 'edit' (got '%1')").arg(mode));
    }
    if (notebookId.isEmpty()) {
        store_->setPageShareAccess(pageId, contactId, mode,
                                   request.params.value(QStringLiteral("includeChildPages")).toBool(false));
    } else {
        store_->setNotebookShareAccess(notebookId, contactId, mode);
    }
    result.insert(QStringLiteral("granted"), true);
    result.insert(QStringLiteral("accessMode"), mode);
    return okResponse(result);
}

ControlResponse DaemonApplication::handleControlCommand(const ControlRequest& request) {
    const QString& cmd = request.command;

    if (cmd == QLatin1String("status")) {
        QJsonObject workspaceObj;
        workspaceObj.insert(QStringLiteral("path"), canonicalWorkspace_);
        workspaceObj.insert(QStringLiteral("storageId"), store_ ? store_->workspaceStorageId() : QString());
        workspaceObj.insert(QStringLiteral("schemaVersion"), store_ ? store_->schemaVersion() : 0);

        QJsonObject apiObj;
        apiObj.insert(QStringLiteral("serving"), apiHost_.serving());
        apiObj.insert(QStringLiteral("scopeKey"), scopeKey_);
        apiObj.insert(QStringLiteral("socket"), apiHost_.socketPath());

        QJsonObject syncObj;
        if (syncPolicy_) {
            syncObj = QJsonObject::fromVariantMap(syncPolicy_->statusSnapshot());
        } else {
            syncObj.insert(QStringLiteral("enabled"), false);
        }

        QJsonObject exportsObj;
        if (autoExportManager_) {
            exportsObj = autoExportManager_->summaryJson();
        } else {
            exportsObj.insert(QStringLiteral("ruleCount"), 0);
            exportsObj.insert(QStringLiteral("enabledCount"), 0);
            exportsObj.insert(QStringLiteral("failingCount"), 0);
        }

        QJsonObject result;
        result.insert(QStringLiteral("version"), QStringLiteral(ZINC_APP_VERSION));
        result.insert(QStringLiteral("pid"), static_cast<qint64>(QCoreApplication::applicationPid()));
        result.insert(QStringLiteral("state"), stateName(state_));
        result.insert(QStringLiteral("ready"), state_ == LifecycleState::Ready);
        result.insert(QStringLiteral("uptimeMs"), uptime_.isValid() ? uptime_.elapsed() : 0);
        result.insert(QStringLiteral("workspace"), workspaceObj);
        result.insert(QStringLiteral("api"), apiObj);
        result.insert(QStringLiteral("sync"), syncObj);
        result.insert(QStringLiteral("exports"), exportsObj);
        return okResponse(std::move(result));
    }

    if (cmd == QLatin1String("stop")) {
        QTimer::singleShot(0, this, [this]() {
            requestShutdown(QStringLiteral("control-stop"), kExitOk);
        });
        return okResponse(QJsonObject{{QStringLiteral("stopping"), true}});
    }

    if (state_ != LifecycleState::Ready) {
        return errorResponse(QStringLiteral("not-ready"),
                             QStringLiteral("Daemon is not ready (state: %1)").arg(stateName(state_)));
    }

    if (cmd == QLatin1String("sync.status")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return okResponse(QJsonObject{{QStringLiteral("enabled"), false}});
        }
        return okResponse(QJsonObject::fromVariantMap(syncPolicy_->detailedStatus()));
    }

    if (cmd == QLatin1String("sync.identity")) {
        if (!config_.sync.enabled || !syncController_) {
            return okResponse(QJsonObject{
                {QStringLiteral("enabled"), false},
                {QStringLiteral("deviceId"), QString()},
                {QStringLiteral("deviceName"), QString()},
                {QStringLiteral("userName"), QString()},
                {QStringLiteral("publicKeyFingerprint"), QString()},
            });
        }
        return okResponse(QJsonObject{
            {QStringLiteral("enabled"), true},
            {QStringLiteral("deviceId"), syncController_->localDeviceId()},
            {QStringLiteral("deviceName"), syncController_->deviceName()},
            {QStringLiteral("userName"), syncPolicy_ ? syncPolicy_->shareUserName() : QString()},
            {QStringLiteral("publicKeyFingerprint"), syncController_->localPublicKeyFingerprint()},
        });
    }

    if (cmd == QLatin1String("sync.now")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        syncPolicy_->triggerSyncNow();
        return okResponse(QJsonObject{{QStringLiteral("triggered"), true}});
    }

    if (cmd == QLatin1String("sync.pair.request")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        const QString host = request.params.value(QStringLiteral("host")).toString().trimmed();
        int port = 0;
        if (host.isEmpty() || !readStrictPort(request.params, &port)) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("sync.pair.request requires 'host' and valid 'port' (1..65535)"));
        }
        const QString deviceId = request.params.value(QStringLiteral("deviceId")).toString().trimmed();
        QString err;
        if (!syncPolicy_->requestPairing(host, port, deviceId, &err)) {
            return errorResponse(QStringLiteral("sync-error"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("requested"), true},
            {QStringLiteral("host"), host},
            {QStringLiteral("port"), port},
        });
    }

    if (cmd == QLatin1String("sync.pair.list")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        return okResponse(QJsonObject{
            {QStringLiteral("requests"), QJsonArray::fromVariantList(syncPolicy_->listPendingRequests())},
        });
    }

    if (cmd == QLatin1String("sync.pair.approve")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        const QString deviceId = request.params.value(QStringLiteral("deviceId")).toString().trimmed();
        if (deviceId.isEmpty()) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("sync.pair.approve requires 'deviceId'"));
        }
        const QString fingerprint = request.params.value(QStringLiteral("fingerprint")).toString().trimmed();
        QString err;
        if (!syncPolicy_->approvePendingRequest(deviceId, fingerprint, &err)) {
            return errorResponse(QStringLiteral("sync-error"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("approved"), true},
            {QStringLiteral("deviceId"), deviceId},
        });
    }

    if (cmd == QLatin1String("sync.pair.reject")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        const QString deviceId = request.params.value(QStringLiteral("deviceId")).toString().trimmed();
        if (deviceId.isEmpty()) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("sync.pair.reject requires 'deviceId'"));
        }
        const bool block = request.params.value(QStringLiteral("block")).toBool(false);
        const QString reason = request.params.value(QStringLiteral("reason")).toString();
        QString err;
        if (!syncPolicy_->rejectPendingRequest(deviceId, block, reason, &err)) {
            return errorResponse(QStringLiteral("sync-error"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("rejected"), true},
            {QStringLiteral("deviceId"), deviceId},
            {QStringLiteral("blocked"), block},
        });
    }

    if (cmd == QLatin1String("sync.unpair")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        const QString deviceId = request.params.value(QStringLiteral("deviceId")).toString().trimmed();
        if (deviceId.isEmpty()) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("sync.unpair requires 'deviceId'"));
        }
        QString err;
        if (!syncPolicy_->unpairDevice(deviceId, &err)) {
            return errorResponse(QStringLiteral("sync-error"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("unpaired"), true},
            {QStringLiteral("deviceId"), deviceId},
        });
    }

    if (cmd == QLatin1String("sync.unblock")) {
        if (!config_.sync.enabled || !syncPolicy_) {
            return errorResponse(QStringLiteral("sync-disabled"), QStringLiteral("Sync is disabled"));
        }
        const QString deviceId = request.params.value(QStringLiteral("deviceId")).toString().trimmed();
        if (deviceId.isEmpty()) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("sync.unblock requires 'deviceId'"));
        }
        QString err;
        if (!syncPolicy_->unblockDevice(deviceId, &err)) {
            return errorResponse(QStringLiteral("sync-error"), err);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("unblocked"), true},
            {QStringLiteral("deviceId"), deviceId},
        });
    }

    if (cmd.startsWith(QLatin1String("share."))) {
        return handleShareCommand(request);
    }

    if (cmd == QLatin1String("conflicts.list")) {
        if (!store_ || !store_->isReady()) {
            return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Workspace is not ready"));
        }
        return okResponse(QJsonObject{
            {QStringLiteral("conflicts"), QJsonArray::fromVariantList(store_->getPageConflicts())},
        });
    }

    if (cmd == QLatin1String("conflicts.show")) {
        if (!store_ || !store_->isReady()) {
            return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Workspace is not ready"));
        }
        const QString pageId = request.params.value(QStringLiteral("pageId")).toString().trimmed();
        if (pageId.isEmpty()) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("conflicts.show requires 'pageId'"));
        }
        const QVariantMap conflict = store_->getPageConflict(pageId);
        if (conflict.isEmpty()) {
            return errorResponse(QStringLiteral("not-found"),
                                 QStringLiteral("No conflict found for page %1").arg(pageId));
        }
        QJsonObject result = QJsonObject::fromVariantMap(conflict);
        result.insert(QStringLiteral("mergePreview"),
                      QJsonObject::fromVariantMap(store_->previewMergeForPageConflict(pageId)));
        return okResponse(std::move(result));
    }

    if (cmd == QLatin1String("conflicts.resolve")) {
        if (!store_ || !store_->isReady()) {
            return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Workspace is not ready"));
        }
        const QString pageId = request.params.value(QStringLiteral("pageId")).toString().trimmed();
        const QString resolution = request.params.value(QStringLiteral("resolution")).toString().trimmed();
        if (pageId.isEmpty() || (resolution != QLatin1String("local")
                                 && resolution != QLatin1String("remote")
                                 && resolution != QLatin1String("merge"))) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("conflicts.resolve requires 'pageId' and 'resolution' (local|remote|merge)"));
        }
        if (!store_->hasPageConflict(pageId)) {
            return errorResponse(QStringLiteral("not-found"),
                                 QStringLiteral("No conflict found for page %1").arg(pageId));
        }
        if (resolution == QLatin1String("merge")) {
            const QVariantMap preview = store_->previewMergeForPageConflict(pageId);
            if (preview.value(QStringLiteral("kind")).toString() != QLatin1String("clean")) {
                return errorResponse(QStringLiteral("merge-conflict"),
                                     QStringLiteral("Conflict for page %1 cannot be merged cleanly").arg(pageId));
            }
        }
        store_->resolvePageConflict(pageId, resolution);
        if (store_->hasPageConflict(pageId)) {
            return errorResponse(QStringLiteral("resolve-failed"),
                                 QStringLiteral("Failed to resolve conflict for page %1").arg(pageId));
        }
        return okResponse(QJsonObject{
            {QStringLiteral("resolved"), true},
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("resolution"), resolution},
        });
    }

    if (cmd == QLatin1String("export.list")) {
        if (!autoExportManager_) {
            return okResponse(QJsonObject{{QStringLiteral("rules"), QJsonArray{}}});
        }
        return okResponse(QJsonObject{
            {QStringLiteral("rules"), autoExportManager_->listRulesJson()},
        });
    }

    if (cmd == QLatin1String("export.add")) {
        if (!autoExportManager_) {
            return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Auto-export manager is not ready"));
        }
        QString parseErr;
        auto parsed = ruleFromJson(request.params, AutoExportSource::Dynamic, &parseErr);
        if (!parsed) {
            return errorResponse(QStringLiteral("invalid-arguments"), parseErr);
        }
        const auto addRes = autoExportManager_->addDynamicRule(std::move(*parsed));
        if (!addRes.ok) {
            return errorResponse(addRes.errorCode, addRes.errorMessage);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("added"), true},
            {QStringLiteral("rule"), addRes.ruleJson},
        });
    }

    if (cmd == QLatin1String("export.remove")) {
        if (!autoExportManager_) {
            return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Auto-export manager is not ready"));
        }
        const QString id = request.params.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty()) {
            return errorResponse(QStringLiteral("invalid-arguments"),
                                 QStringLiteral("export.remove requires 'id'"));
        }
        const auto rmRes = autoExportManager_->removeDynamicRule(id);
        if (!rmRes.ok) {
            return errorResponse(rmRes.errorCode, rmRes.errorMessage);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("removed"), true},
            {QStringLiteral("id"), id},
        });
    }

    if (cmd == QLatin1String("export.run")) {
        if (!autoExportManager_) {
            return errorResponse(QStringLiteral("not-ready"), QStringLiteral("Auto-export manager is not ready"));
        }
        const QString id = request.params.value(QStringLiteral("id")).toString().trimmed();
        if (!id.isEmpty()) {
            const auto runRes = autoExportManager_->runRuleNow(id);
            if (!runRes.found) {
                return errorResponse(QStringLiteral("not-found"), runRes.error);
            }
            if (!runRes.ok) {
                return errorResponse(QStringLiteral("export-failed"), runRes.error);
            }
            return okResponse(QJsonObject{
                {QStringLiteral("results"), QJsonArray{runRes.json}},
            });
        }
        const auto allRes = autoExportManager_->runAllEnabledNow();
        if (!allRes.ok) {
            return errorResponse(QStringLiteral("export-failed"), allRes.summaryError);
        }
        return okResponse(QJsonObject{
            {QStringLiteral("results"), allRes.results},
        });
    }

    return errorResponse(QStringLiteral("unknown-command"),
                         QStringLiteral("Unknown control command: %1").arg(cmd));
}

void DaemonApplication::teardown(const QString& reason) {
    apiHost_.revokeQueued(reason);
    if (controlServer_) {
        controlServer_->close();
        controlServer_.reset();
    }
    if (syncPolicy_) {
        syncPolicy_->shutdown(std::min(5000, std::max(100, config_.shutdownTimeoutMs / 2)));
        syncPolicy_.reset();
    }
    syncController_.reset();
    if (autoExportManager_) {
        const bool flushPending = (reason != QLatin1String("startup-failed")
                                   && reason != QLatin1String("destroyed"));
        autoExportManager_->shutdown(flushPending);
        autoExportManager_.reset();
    }
    services_.reset();
    store_.reset();
    apiHost_.shutdown(reason);
}

void DaemonApplication::requestShutdown(const QString& reason, int exitCode) {
    if (shuttingDown_) {
        return;
    }
    shuttingDown_ = true;
    state_ = LifecycleState::Stopping;
    exitCode_ = exitCode;

    shutdownTimer_.setSingleShot(true);
    connect(&shutdownTimer_, &QTimer::timeout, this, []() {
        qCritical() << "Daemon shutdown timed out; forcing exit";
        QCoreApplication::exit(kExitRuntimeError);
    });
    shutdownTimer_.start(config_.shutdownTimeoutMs);

    const QString effectiveReason = reason.trimmed().isEmpty() ? QStringLiteral("shutdown") : reason.trimmed();
    teardown(effectiveReason);

    shutdownTimer_.stop();
    QCoreApplication::exit(exitCode_);
}

} // namespace zinc::daemon
