#include "mcp/McpProtocol.hpp"

#include <QJsonDocument>
#include <QJsonParseError>

#include <cmath>
#include <limits>

namespace zinc::mcp {

namespace {

bool isExactJsonInteger(const QJsonValue& v, qint64* out = nullptr) {
    if (!v.isDouble()) {
        return false;
    }
    const double d = v.toDouble();
    if (!std::isfinite(d) || std::trunc(d) != d) {
        return false;
    }
    // Check 53-bit exact integer range for JSON numbers
    constexpr double kMaxSafe = 9007199254740991.0;
    if (d < -kMaxSafe || d > kMaxSafe) {
        return false;
    }
    if (out) {
        *out = static_cast<qint64>(d);
    }
    return true;
}

JsonRpcParseResult parseFailure(int code, const QString& message, const QJsonValue& id = QJsonValue::Null) {
    JsonRpcParseResult out;
    out.errorCode = code;
    out.errorMessage = message;
    out.errorId = id;
    return out;
}

} // namespace

JsonRpcParseResult parseJsonRpcLine(const QByteArray& line) {
    if (line.size() > kMaxInboundMessageBytes) {
        return parseFailure(kInvalidRequest, QStringLiteral("Message exceeds maximum inbound size"));
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return parseFailure(kParseError, QStringLiteral("Parse error: invalid JSON"));
    }
    if (!doc.isObject()) {
        return parseFailure(kInvalidRequest, QStringLiteral("Invalid Request: message must be a JSON object"));
    }

    const QJsonObject obj = doc.object();
    std::optional<QJsonValue> id;
    if (obj.contains(QStringLiteral("id"))) {
        const QJsonValue rawId = obj.value(QStringLiteral("id"));
        qint64 intId = 0;
        if (rawId.isString()) {
            id = rawId;
        } else if (isExactJsonInteger(rawId, &intId)) {
            id = QJsonValue(intId);
        } else {
            return parseFailure(kInvalidRequest, QStringLiteral("Invalid Request: 'id' must be a string or integer"));
        }
    }

    const QJsonValue echoId = id.value_or(QJsonValue::Null);
    if (obj.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0")) {
        return parseFailure(kInvalidRequest, QStringLiteral("Invalid Request: 'jsonrpc' must be '2.0'"), echoId);
    }

    const QJsonValue methodVal = obj.value(QStringLiteral("method"));
    if (!methodVal.isString() || methodVal.toString().isEmpty()) {
        return parseFailure(kInvalidRequest, QStringLiteral("Invalid Request: 'method' must be a non-empty string"), echoId);
    }

    JsonRpcMessage msg;
    msg.id = id;
    msg.method = methodVal.toString();

    if (obj.contains(QStringLiteral("params"))) {
        const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
        if (!paramsVal.isObject()) {
            return parseFailure(kInvalidParams, QStringLiteral("Invalid params: 'params' must be a JSON object"), echoId);
        }
        msg.params = paramsVal.toObject();
        msg.hasParams = true;
    }

    JsonRpcParseResult ok;
    ok.message = std::move(msg);
    return ok;
}

QString negotiateProtocolVersion(const QString& requestedVersion) {
    if (requestedVersion == QLatin1String(kProtocolVersion)) {
        return QString::fromLatin1(kProtocolVersion);
    }
    return QString::fromLatin1(kProtocolVersion);
}

QJsonObject makeInitializeResult(const QString& negotiatedVersion, const QString& serverVersion) {
    return QJsonObject{
        {QStringLiteral("protocolVersion"), negotiatedVersion},
        {QStringLiteral("capabilities"),
         QJsonObject{
             {QStringLiteral("tools"), QJsonObject{{QStringLiteral("listChanged"), false}}},
         }},
        {QStringLiteral("serverInfo"),
         QJsonObject{
             {QStringLiteral("name"), QString::fromLatin1(kServerName)},
             {QStringLiteral("version"), serverVersion},
         }},
    };
}

QByteArray serializeJsonRpcResult(const QJsonValue& id, const QJsonObject& result) {
    const QJsonObject obj{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("result"), result},
    };
    QByteArray out = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    out.append('\n');
    return out;
}

QByteArray serializeJsonRpcError(const QJsonValue& id, int code, const QString& message, const QJsonValue& data) {
    QJsonObject errObj{
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
    if (!data.isUndefined()) {
        errObj.insert(QStringLiteral("data"), data);
    }
    const QJsonObject obj{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), id},
        {QStringLiteral("error"), errObj},
    };
    QByteArray out = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    out.append('\n');
    return out;
}

} // namespace zinc::mcp
