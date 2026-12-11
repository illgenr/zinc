#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <optional>

namespace zinc::mcp {

inline constexpr const char* kProtocolVersion = "2025-11-25";
inline constexpr const char* kServerName = "zinc-mcp";
inline constexpr qsizetype kMaxInboundMessageBytes = 8 * 1024 * 1024;
inline constexpr int kDefaultMaxPendingRequests = 16;

inline constexpr int kParseError = -32700;
inline constexpr int kInvalidRequest = -32600;
inline constexpr int kMethodNotFound = -32601;
inline constexpr int kInvalidParams = -32602;
inline constexpr int kInternalError = -32603;
inline constexpr int kServerOverloaded = -32000;

struct JsonRpcMessage {
    std::optional<QJsonValue> id;
    QString method;
    QJsonObject params;
    bool hasParams = false;
};

struct JsonRpcParseResult {
    std::optional<JsonRpcMessage> message;
    int errorCode = 0;
    QString errorMessage;
    QJsonValue errorId = QJsonValue::Null;
};

[[nodiscard]] JsonRpcParseResult parseJsonRpcLine(const QByteArray& line);

[[nodiscard]] QString negotiateProtocolVersion(const QString& requestedVersion);

[[nodiscard]] QJsonObject makeInitializeResult(const QString& negotiatedVersion, const QString& serverVersion);

[[nodiscard]] QByteArray serializeJsonRpcResult(const QJsonValue& id, const QJsonObject& result);

[[nodiscard]] QByteArray serializeJsonRpcError(
    const QJsonValue& id,
    int code,
    const QString& message,
    const QJsonValue& data = QJsonValue::Undefined);

} // namespace zinc::mcp
