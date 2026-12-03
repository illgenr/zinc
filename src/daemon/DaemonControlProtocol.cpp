#include "daemon/DaemonControlProtocol.hpp"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>

#include <cmath>

namespace zinc::daemon {
namespace {

bool failParse(QString* error, const QString& message) {
    if (error) *error = message;
    return false;
}

bool parseVersionField(const QJsonObject& obj, int* versionOut, QString* error) {
    const QJsonValue v = obj.value(QStringLiteral("version"));
    if (!v.isDouble()) {
        return failParse(error, QStringLiteral("Missing or non-numeric control protocol 'version'"));
    }
    const double raw = v.toDouble();
    if (!std::isfinite(raw) || std::floor(raw) != raw) {
        return failParse(error, QStringLiteral("Control protocol 'version' must be an integer"));
    }
    const int ver = static_cast<int>(raw);
    if (ver != kControlProtocolVersion) {
        return failParse(error, QStringLiteral("Unsupported control protocol version %1").arg(ver));
    }
    *versionOut = ver;
    return true;
}

} // namespace

std::optional<ControlRequest> parseControlRequest(const QByteArray& bytes, QString* error) {
    if (bytes.size() > kControlMaxFrameBytes) {
        failParse(error, QStringLiteral("Control request exceeds maximum frame size"));
        return std::nullopt;
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        failParse(error, QStringLiteral("Control request must be a JSON object"));
        return std::nullopt;
    }

    const QJsonObject obj = doc.object();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (it.key() != QLatin1String("version")
            && it.key() != QLatin1String("command")
            && it.key() != QLatin1String("params")) {
            failParse(error, QStringLiteral("Unexpected control request field '%1'").arg(it.key()));
            return std::nullopt;
        }
    }

    ControlRequest req;
    if (!parseVersionField(obj, &req.version, error)) {
        return std::nullopt;
    }

    const QJsonValue cmdVal = obj.value(QStringLiteral("command"));
    if (!cmdVal.isString() || cmdVal.toString().trimmed().isEmpty()) {
        failParse(error, QStringLiteral("Control request 'command' must be a non-empty string"));
        return std::nullopt;
    }
    req.command = cmdVal.toString().trimmed();

    if (obj.contains(QStringLiteral("params"))) {
        const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
        if (!paramsVal.isObject()) {
            failParse(error, QStringLiteral("Control request 'params' must be a JSON object"));
            return std::nullopt;
        }
        req.params = paramsVal.toObject();
    }

    if (error) error->clear();
    return req;
}

QByteArray serializeControlRequest(const ControlRequest& request) {
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), request.version);
    obj.insert(QStringLiteral("command"), request.command);
    if (!request.params.isEmpty()) {
        obj.insert(QStringLiteral("params"), request.params);
    }
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

std::optional<ControlResponse> parseControlResponse(const QByteArray& bytes, QString* error) {
    if (bytes.size() > kControlMaxFrameBytes) {
        failParse(error, QStringLiteral("Control response exceeds maximum frame size"));
        return std::nullopt;
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        failParse(error, QStringLiteral("Control response must be a JSON object"));
        return std::nullopt;
    }

    const QJsonObject obj = doc.object();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (it.key() != QLatin1String("version")
            && it.key() != QLatin1String("ok")
            && it.key() != QLatin1String("result")
            && it.key() != QLatin1String("errorCode")
            && it.key() != QLatin1String("errorMessage")) {
            failParse(error, QStringLiteral("Unexpected control response field '%1'").arg(it.key()));
            return std::nullopt;
        }
    }

    ControlResponse resp;
    if (!parseVersionField(obj, &resp.version, error)) {
        return std::nullopt;
    }

    const QJsonValue okVal = obj.value(QStringLiteral("ok"));
    if (!okVal.isBool()) {
        failParse(error, QStringLiteral("Control response 'ok' must be a boolean"));
        return std::nullopt;
    }
    resp.ok = okVal.toBool();

    if (obj.contains(QStringLiteral("result"))) {
        const QJsonValue resultVal = obj.value(QStringLiteral("result"));
        if (!resultVal.isObject()) {
            failParse(error, QStringLiteral("Control response 'result' must be a JSON object"));
            return std::nullopt;
        }
        resp.result = resultVal.toObject();
    }

    if (obj.contains(QStringLiteral("errorCode"))) {
        const QJsonValue codeVal = obj.value(QStringLiteral("errorCode"));
        if (!codeVal.isString()) {
            failParse(error, QStringLiteral("Control response 'errorCode' must be a string"));
            return std::nullopt;
        }
        resp.errorCode = codeVal.toString();
    }

    if (obj.contains(QStringLiteral("errorMessage"))) {
        const QJsonValue msgVal = obj.value(QStringLiteral("errorMessage"));
        if (!msgVal.isString()) {
            failParse(error, QStringLiteral("Control response 'errorMessage' must be a string"));
            return std::nullopt;
        }
        resp.errorMessage = msgVal.toString();
    }

    if (error) error->clear();
    return resp;
}

QByteArray serializeControlResponse(const ControlResponse& response, bool pretty) {
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), response.version);
    obj.insert(QStringLiteral("ok"), response.ok);
    if (response.ok || !response.result.isEmpty()) {
        obj.insert(QStringLiteral("result"), response.result);
    }
    if (!response.ok) {
        if (!response.errorCode.isEmpty()) {
            obj.insert(QStringLiteral("errorCode"), response.errorCode);
        }
        if (!response.errorMessage.isEmpty()) {
            obj.insert(QStringLiteral("errorMessage"), response.errorMessage);
        }
    }
    return QJsonDocument(obj).toJson(pretty ? QJsonDocument::Indented : QJsonDocument::Compact);
}

} // namespace zinc::daemon
