#include "mcp/McpServer.hpp"

#include <QJsonArray>
#include <QJsonObject>

namespace zinc::mcp {

namespace {

bool jsonValuesEqual(const QJsonValue& a, const QJsonValue& b) {
    if (a.type() != b.type()) {
        return false;
    }
    if (a.isString()) {
        return a.toString() == b.toString();
    }
    if (a.isDouble()) {
        return a.toInteger() == b.toInteger() && a.toDouble() == b.toDouble();
    }
    return a == b;
}

QString unavailableErrorCode(const QString& reason) {
    if (reason == QLatin1String("no-workspace")) {
        return QStringLiteral("workspace-unavailable");
    }
    if (reason == QLatin1String("missing-capability")) {
        return QStringLiteral("permission-denied");
    }
    if (reason == QLatin1String("ui-required")) {
        return QStringLiteral("ui-required");
    }
    return QStringLiteral("unsupported-operation");
}

} // namespace

McpServer::McpServer(
    BackendAdapter& backend,
    McpServerOptions options,
    WriteCallback writeFn,
    QObject* parent)
    : QObject(parent)
    , backend_(backend)
    , options_(std::move(options))
    , write_(std::move(writeFn))
    , configuredWorkspace_(options_.initialWorkspace)
    , pinnedWorkspace_(options_.initialWorkspace) {
    if (options_.maxPendingRequests < 1) {
        options_.maxPendingRequests = 1;
    }
}

void McpServer::handleLine(const QByteArray& line) {
    if (shuttingDown_ || line.isEmpty()) {
        return;
    }

    const JsonRpcParseResult parsed = parseJsonRpcLine(line);
    if (!parsed.message.has_value()) {
        sendError(parsed.errorId, parsed.errorCode, parsed.errorMessage);
        return;
    }

    const JsonRpcMessage& msg = *parsed.message;
    if (msg.id.has_value()) {
        handleRequest(msg);
    } else {
        handleNotification(msg);
    }
}

void McpServer::handleOversizedLine() {
    if (shuttingDown_) {
        return;
    }
    sendError(QJsonValue::Null, kInvalidRequest, QStringLiteral("Message exceeds maximum inbound size"));
}

void McpServer::handleInputClosed() {
    if (shuttingDown_) {
        return;
    }
    shuttingDown_ = true;
    pendingQueue_.clear();
    activeCall_.reset();
    backend_.cancelActive([this] { emit finished(); });
}

void McpServer::handleNotification(const JsonRpcMessage& msg) {
    if (msg.method == QLatin1String("notifications/initialized")) {
        if (lifecycle_ == Lifecycle::Initializing) {
            lifecycle_ = Lifecycle::Ready;
            initializedNotificationSeen_ = true;
        }
        return;
    }

    if (msg.method == QLatin1String("notifications/cancelled")) {
        if (!msg.hasParams || !msg.params.contains(QStringLiteral("requestId"))) {
            return;
        }
        const QJsonValue targetId = msg.params.value(QStringLiteral("requestId"));
        for (auto it = pendingQueue_.begin(); it != pendingQueue_.end(); ++it) {
            if (jsonValuesEqual(it->rpcId, targetId)) {
                pendingQueue_.erase(it);
                return;
            }
        }
        if (activeCall_.has_value() && jsonValuesEqual(activeCall_->rpcId, targetId)) {
            activeCall_.reset();
            backend_.cancelActive([this] {
                backendInFlight_ = false;
                pumpQueue();
            });
        }
        return;
    }
}

void McpServer::handleRequest(const JsonRpcMessage& msg) {
    const QJsonValue& id = *msg.id;

    if (msg.method == QLatin1String("ping")) {
        sendResult(id, QJsonObject{});
        return;
    }

    if (msg.method == QLatin1String("initialize")) {
        if (lifecycle_ != Lifecycle::Uninitialized) {
            sendError(id, kInvalidRequest, QStringLiteral("Server is already initialized"));
            return;
        }
        if (!msg.hasParams) {
            sendError(id, kInvalidParams, QStringLiteral("Missing 'params' for initialize"));
            return;
        }
        const QJsonValue verVal = msg.params.value(QStringLiteral("protocolVersion"));
        if (!verVal.isString() || verVal.toString().isEmpty()) {
            sendError(id, kInvalidParams, QStringLiteral("'protocolVersion' must be a non-empty string"));
            return;
        }
        if (msg.params.contains(QStringLiteral("capabilities"))
            && !msg.params.value(QStringLiteral("capabilities")).isObject()) {
            sendError(id, kInvalidParams, QStringLiteral("'capabilities' must be an object"));
            return;
        }
        if (msg.params.contains(QStringLiteral("clientInfo"))
            && !msg.params.value(QStringLiteral("clientInfo")).isObject()) {
            sendError(id, kInvalidParams, QStringLiteral("'clientInfo' must be an object"));
            return;
        }
        lifecycle_ = Lifecycle::Initializing;
        const QString negotiated = negotiateProtocolVersion(verVal.toString());
        sendResult(id, makeInitializeResult(negotiated, options_.serverVersion));
        return;
    }

    if (lifecycle_ == Lifecycle::Uninitialized) {
        sendError(id, kInvalidRequest, QStringLiteral("Server is not initialized"));
        return;
    }

    if (msg.method == QLatin1String("tools/list")) {
        if (msg.hasParams && msg.params.contains(QStringLiteral("cursor"))
            && !msg.params.value(QStringLiteral("cursor")).isString()) {
            sendError(id, kInvalidParams, QStringLiteral("'cursor' must be a string"));
            return;
        }
        sendResult(id, listToolsResult(options_.readOnly));
        return;
    }

    if (msg.method == QLatin1String("tools/call")) {
        if (!msg.hasParams) {
            sendError(id, kInvalidParams, QStringLiteral("Missing 'params' for tools/call"));
            return;
        }
        for (auto it = msg.params.constBegin(); it != msg.params.constEnd(); ++it) {
            const QString& key = it.key();
            if (key != QLatin1String("name") && key != QLatin1String("arguments") && key != QLatin1String("_meta")) {
                sendError(id, kInvalidParams, QStringLiteral("Unknown parameter '%1'").arg(key));
                return;
            }
        }
        const QJsonValue nameVal = msg.params.value(QStringLiteral("name"));
        if (!nameVal.isString() || nameVal.toString().isEmpty()) {
            sendError(id, kInvalidParams, QStringLiteral("'name' must be a non-empty string"));
            return;
        }
        QJsonObject arguments;
        if (msg.params.contains(QStringLiteral("arguments"))) {
            const QJsonValue argsVal = msg.params.value(QStringLiteral("arguments"));
            if (!argsVal.isObject()) {
                sendError(id, kInvalidParams, QStringLiteral("'arguments' must be an object"));
                return;
            }
            arguments = argsVal.toObject();
        }

        const ToolCallMapping mapped = validateAndMapToolCall(nameVal.toString(), arguments, options_.readOnly);
        if (!mapped.call.has_value()) {
            sendError(id, kInvalidParams, mapped.errorMessage);
            return;
        }

        if (backendInFlight_ && static_cast<int>(pendingQueue_.size()) >= options_.maxPendingRequests) {
            sendError(id, kServerOverloaded, QStringLiteral("Too many pending tool requests"));
            return;
        }

        pendingQueue_.push_back(PendingToolCall{id, *mapped.call});
        pumpQueue();
        return;
    }

    sendError(id, kMethodNotFound, QStringLiteral("Method not found: %1").arg(msg.method));
}

void McpServer::sendResult(const QJsonValue& id, const QJsonObject& result) {
    if (shuttingDown_) {
        return;
    }
    if (!write_(serializeJsonRpcResult(id, result))) {
        handleInputClosed();
    }
}

void McpServer::sendError(const QJsonValue& id, int code, const QString& message, const QJsonValue& data) {
    if (shuttingDown_) {
        return;
    }
    if (!write_(serializeJsonRpcError(id, code, message, data))) {
        handleInputClosed();
    }
}

QString McpServer::nextBackendId() {
    return QStringLiteral("mcp-%1").arg(++nextBackendSeq_);
}

void McpServer::pumpQueue() {
    if (shuttingDown_ || backendInFlight_ || pendingQueue_.empty()) {
        return;
    }

    activeCall_ = std::move(pendingQueue_.front());
    pendingQueue_.pop_front();
    backendInFlight_ = true;

    if (described_) {
        executeActiveToolCall();
        return;
    }

    BackendRequest describeReq;
    describeReq.id = nextBackendId();
    describeReq.method = QStringLiteral("api.describe");
    describeReq.workspace = pinnedWorkspace_;

    backend_.invoke(describeReq, [this](BackendResponse resp) {
        if (shuttingDown_ || !activeCall_.has_value()) {
            return;
        }
        if (!resp.ok) {
            finishActiveCall(formatToolError(resp.errorCode, resp.errorMessage, resp.errorDetails));
            return;
        }

        const QString resultWs = resp.result.value(QStringLiteral("workspace")).toString();
        const QString resolvedToken = !resultWs.isEmpty() ? resultWs : resp.workspace.value_or(QString());
        if (resolvedToken.isEmpty()) {
            finishActiveCall(formatToolError(
                QStringLiteral("workspace-unavailable"),
                QStringLiteral("No workspace is open in Zinc."),
                QJsonObject{{QStringLiteral("reason"), QStringLiteral("none-open")}}));
            return;
        }
        if (pinnedWorkspace_.has_value() && *pinnedWorkspace_ != resolvedToken) {
            finishActiveCall(formatToolError(
                QStringLiteral("workspace-unavailable"),
                QStringLiteral("The active Zinc workspace does not match the configured workspace token."),
                QJsonObject{{QStringLiteral("reason"), QStringLiteral("mismatch")}}));
            return;
        }

        pinnedWorkspace_ = resolvedToken;
        discoveredOps_.clear();
        const QJsonArray ops = resp.result.value(QStringLiteral("operations")).toArray();
        for (const QJsonValue& opVal : ops) {
            const QJsonObject opObj = opVal.toObject();
            const QString name = opObj.value(QStringLiteral("name")).toString();
            if (!name.isEmpty()) {
                discoveredOps_.insert(name, DiscoveredOp{
                    opObj.value(QStringLiteral("available")).toBool(false),
                    opObj.value(QStringLiteral("unavailableReason")).toString(),
                });
            }
        }
        const qint64 maxFrame = resp.result.value(QStringLiteral("limits")).toObject()
                                    .value(QStringLiteral("maxFrameBytes")).toInteger(0);
        if (maxFrame > 0) {
            backend_.setMaxResponseBytes(maxFrame + 65536);
        }
        described_ = true;
        executeActiveToolCall();
    });
}

void McpServer::executeActiveToolCall() {
    if (shuttingDown_ || !activeCall_.has_value()) {
        return;
    }

    const QString& method = activeCall_->mapped.zincMethod;
    if (!discoveredOps_.contains(method)) {
        finishActiveCall(formatToolError(
            QStringLiteral("unsupported-operation"),
            QStringLiteral("Operation '%1' is not supported by the Zinc backend.").arg(method),
            QJsonObject{{QStringLiteral("method"), method}}));
        return;
    }
    const DiscoveredOp op = discoveredOps_.value(method);
    if (!op.available) {
        const QString code = unavailableErrorCode(op.unavailableReason);
        finishActiveCall(formatToolError(
            code,
            QStringLiteral("Operation '%1' is currently unavailable.").arg(method),
            op.unavailableReason.isEmpty()
                ? QJsonObject{}
                : QJsonObject{{QStringLiteral("reason"), op.unavailableReason}}));
        return;
    }

    BackendRequest req;
    req.id = nextBackendId();
    req.method = method;
    req.workspace = pinnedWorkspace_;
    req.params = activeCall_->mapped.zincParams;

    backend_.invoke(req, [this](BackendResponse resp) {
        if (shuttingDown_ || !activeCall_.has_value()) {
            return;
        }
        if (!resp.ok) {
            finishActiveCall(formatToolError(resp.errorCode, resp.errorMessage, resp.errorDetails));
            return;
        }
        if (resp.workspace.has_value() && pinnedWorkspace_.has_value() && *resp.workspace != *pinnedWorkspace_) {
            finishActiveCall(formatToolError(
                QStringLiteral("workspace-unavailable"),
                QStringLiteral("The response workspace does not match the pinned session workspace."),
                QJsonObject{{QStringLiteral("reason"), QStringLiteral("mismatch")}}));
            return;
        }
        finishActiveCall(formatToolSuccess(activeCall_->mapped.toolName, resp.result));
    });
}

void McpServer::finishActiveCall(const QJsonObject& toolResult) {
    if (!activeCall_.has_value()) {
        backendInFlight_ = false;
        pumpQueue();
        return;
    }
    const QJsonValue rpcId = activeCall_->rpcId;
    activeCall_.reset();
    backendInFlight_ = false;
    sendResult(rpcId, toolResult);
    pumpQueue();
}

} // namespace zinc::mcp
