#pragma once

// Local IPC server of the application API (docs/application-api.md section 8a). One per GUI process,
// separate from the window-message channel of SingleInstance. It frames requests (application/Frame),
// enforces the connection and in-flight limits, and runs each request through the one Dispatcher on the
// GUI thread with a context built at that moment (so a workspace switch is seen immediately).

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>

#include <deque>
#include <functional>
#include <memory>

#include "application/Dispatcher.hpp"
#include "application/ExecutionContext.hpp"
#include "application/Frame.hpp"
#include "application/Limits.hpp"

class QLocalServer;
class QLocalSocket;
class QTimer;

namespace zinc::ui {

struct ApiServerHooks {
    // Fresh context for the request about to run (workspace, live or unavailable).
    std::function<application::ExecutionContext()> context;
    // Token of the open workspace, empty when none. A request queued under one token and found under
    // another is answered workspace-unavailable instead of running.
    std::function<QString()> workspaceToken;
};

struct ApiServerOptions {
    int maxConnections = application::limits::kMaxConnections;
    int maxInFlight = application::limits::kMaxInFlightPerConnection;
    int requestTimeoutMs = application::limits::kRequestTimeoutMs;
    int frameReadTimeoutMs = 10000;  // a partial frame that stalls longer closes the connection
    qint64 maxFrameBytes = application::limits::kMaxFrameBytes;
};

class ApiServer : public QObject {
    Q_OBJECT

public:
    explicit ApiServer(ApiServerHooks hooks, ApiServerOptions options = {}, QObject* parent = nullptr);
    ~ApiServer() override;

    enum class ListenResult { Listening, AlreadyOwned, Failed };
    // Listens on `socketName`. A live server already there is AlreadyOwned (never taken over); a
    // leftover socket file of a dead process is replaced.
    [[nodiscard]] ListenResult listen(const QString& socketName, QString* error = nullptr);
    [[nodiscard]] bool isListening() const;

    // Shutdown: queued requests are answered workspace-unavailable (reason `reason`), connections
    // closed, the socket removed.
    void close(const QString& reason = QStringLiteral("shutdown"));
    // Workspace switch or closure: queued requests are answered workspace-unavailable; connections stay.
    void revokeQueued(const QString& reason);

    [[nodiscard]] int connectionCount() const { return static_cast<int>(connections_.size()); }
    [[nodiscard]] int queuedCount() const;
    [[nodiscard]] qint64 requestsRun() const { return requestsRun_; }
    // Test hook: process queued requests only when asked, so queue behavior is observable.
    void setPaused(bool paused);

private:
    struct Pending {
        application::ParsedRequest request;
        QString workspaceToken;
        qint64 enqueuedMs = 0;
    };
    struct Connection {
        QLocalSocket* socket = nullptr;
        application::frame::Decoder decoder;
        application::RequestLedger ledger;
        std::deque<Pending> queue;
        bool scheduled = false;
        bool closing = false;
        QTimer* readTimer = nullptr;
    };

    void onNewConnection();
    void onReadyRead(QLocalSocket* socket);
    void onFrame(Connection& c, const QByteArray& payload);
    void reply(Connection& c, application::ResponseEnvelope response);
    void rejectAndClose(Connection& c, application::ApiError error);
    void schedule(Connection& c);
    void processOne(QLocalSocket* socket);
    void drop(QLocalSocket* socket);
    void answerQueued(Connection& c, const QString& reason, const QString& message);

    ApiServerHooks hooks_;
    ApiServerOptions options_;
    application::Dispatcher dispatcher_;
    QLocalServer* server_;
    QHash<QLocalSocket*, std::shared_ptr<Connection>> connections_;
    qint64 requestsRun_ = 0;
    QElapsedTimer clock_;
    bool paused_ = false;
};

} // namespace zinc::ui
