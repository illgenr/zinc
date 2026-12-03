#pragma once

// Core + Network ownership claim and local IPC server host for the application API
// (docs/application-api.md section 8a). Serves a primary endpoint and an optional secondary
// workspace alias endpoint, with zero GUI/QML/LiveDocumentRegistry/ScriptApi dependencies.

#include <QObject>
#include <QString>

#include <memory>

#include "ui/application/ApiServer.hpp"
#include "ui/application/OwnershipClaim.hpp"

namespace zinc::ui {

class ApplicationApiServiceHost : public QObject {
    Q_OBJECT

public:
    struct StartOptions {
        QString scopeKey;
        QString runtimeDirectory;
        int claimTimeoutMs = 1500;
        bool respectDisableEnv = true;
        ApiServerOptions serverOptions;
    };

    explicit ApplicationApiServiceHost(QObject* parent = nullptr);
    ~ApplicationApiServiceHost() override;

    // Acquires the storage ownership claim and listens on the primary local socket. Idempotent.
    bool start(const StartOptions& options, ApiServerHooks hooks, QString* error = nullptr);

    // Best-effort secondary endpoint (e.g., GUI explicit-workspace compatibility alias). Detaches any
    // previous alias first. Returns true immediately if `scopeKey` is empty or matches primary.
    bool attachAlias(const QString& scopeKey, const QString& runtimeDirectory, ApiServerHooks hooks, QString* error = nullptr);
    void detachAlias(const QString& reason = QStringLiteral("switched"));

    // Revokes queued requests on both primary and alias servers without closing connections.
    void revokeQueued(const QString& reason);

    // Closes alias and primary servers and releases all ownership claims.
    void shutdown(const QString& reason = QStringLiteral("shutdown"));

    [[nodiscard]] bool serving() const { return primary_.server && primary_.server->isListening(); }
    [[nodiscard]] QString lastError() const { return lastError_; }
    [[nodiscard]] ApiServer* server() const { return primary_.server.get(); }
    [[nodiscard]] QString scopeKey() const { return primary_.scopeKey; }
    [[nodiscard]] QString socketPath() const { return primary_.socketPath; }
    [[nodiscard]] QString runtimeDirectory() const { return primary_.directory; }
    [[nodiscard]] bool hasAlias() const { return alias_.server && alias_.server->isListening(); }

private:
    struct EndpointBinding {
        std::unique_ptr<OwnershipClaim> claim;
        std::unique_ptr<ApiServer> server;
        QString socketPath;
        QString scopeKey;
        QString directory;
    };

    EndpointBinding primary_;
    EndpointBinding alias_;
    ApiServerOptions serverOptions_;
    QString lastError_;
};

} // namespace zinc::ui
