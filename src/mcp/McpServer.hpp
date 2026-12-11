#pragma once

#include "mcp/BackendInterface.hpp"
#include "mcp/McpProtocol.hpp"
#include "mcp/ToolCatalog.hpp"

#include <QByteArray>
#include <QHash>
#include <QJsonValue>
#include <QObject>
#include <QString>

#include <deque>
#include <functional>
#include <optional>

namespace zinc::mcp {

struct McpServerOptions {
    std::optional<QString> initialWorkspace;
    QString serverVersion;
    int maxPendingRequests = kDefaultMaxPendingRequests;
    bool readOnly = false;
};

using WriteCallback = std::function<bool(const QByteArray&)>;

class McpServer final : public QObject {
    Q_OBJECT

public:
    McpServer(
        BackendAdapter& backend,
        McpServerOptions options,
        WriteCallback writeFn,
        QObject* parent = nullptr);

    [[nodiscard]] bool isShuttingDown() const { return shuttingDown_; }
    [[nodiscard]] std::optional<QString> pinnedWorkspace() const { return pinnedWorkspace_; }

public slots:
    void handleLine(const QByteArray& line);
    void handleOversizedLine();
    void handleInputClosed();

signals:
    void finished();

private:
    enum class Lifecycle { Uninitialized, Initializing, Ready };

    struct PendingToolCall {
        QJsonValue rpcId;
        MappedToolCall mapped;
    };

    struct DiscoveredOp {
        bool available = false;
        QString unavailableReason;
    };

    void handleRequest(const JsonRpcMessage& msg);
    void handleNotification(const JsonRpcMessage& msg);
    void sendResult(const QJsonValue& id, const QJsonObject& result);
    void sendError(const QJsonValue& id, int code, const QString& message, const QJsonValue& data = QJsonValue::Undefined);
    void pumpQueue();
    void executeActiveToolCall();
    void finishActiveCall(const QJsonObject& toolResult);
    QString nextBackendId();

    BackendAdapter& backend_;
    McpServerOptions options_;
    WriteCallback write_;

    Lifecycle lifecycle_ = Lifecycle::Uninitialized;
    bool initializedNotificationSeen_ = false;
    bool shuttingDown_ = false;
    bool backendInFlight_ = false;
    bool described_ = false;

    std::optional<QString> configuredWorkspace_;
    std::optional<QString> pinnedWorkspace_;
    QHash<QString, DiscoveredOp> discoveredOps_;
    quint64 nextBackendSeq_ = 0;

    std::deque<PendingToolCall> pendingQueue_;
    std::optional<PendingToolCall> activeCall_;
};

} // namespace zinc::mcp
