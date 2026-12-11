#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>

#include <functional>
#include <optional>

namespace zinc::mcp {

struct BackendRequest {
    QString id;
    QString method;
    std::optional<QString> workspace;
    QJsonObject params;
};

struct BackendResponse {
    bool ok = false;
    std::optional<QString> workspace;
    QJsonObject result;
    QString errorCode;
    QString errorMessage;
    QJsonObject errorDetails;
};

[[nodiscard]] inline QByteArray serializeBackendRequest(const BackendRequest& req) {
    QJsonObject obj{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("id"), req.id},
        {QStringLiteral("method"), req.method},
    };
    if (req.workspace.has_value()) {
        obj.insert(QStringLiteral("workspace"), *req.workspace);
    }
    if (!req.params.isEmpty()) {
        obj.insert(QStringLiteral("params"), req.params);
    }
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

[[nodiscard]] inline std::optional<BackendResponse> parseBackendResponse(const QByteArray& stdoutBytes) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(stdoutBytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    const QJsonObject obj = doc.object();
    if (!obj.value(QStringLiteral("ok")).isBool() || !obj.value(QStringLiteral("apiVersion")).isDouble()) {
        return std::nullopt;
    }
    BackendResponse resp;
    resp.ok = obj.value(QStringLiteral("ok")).toBool();
    if (obj.value(QStringLiteral("workspace")).isString()) {
        resp.workspace = obj.value(QStringLiteral("workspace")).toString();
    }
    if (resp.ok) {
        if (!obj.value(QStringLiteral("result")).isObject()) {
            return std::nullopt;
        }
        resp.result = obj.value(QStringLiteral("result")).toObject();
        return resp;
    }
    const QJsonValue errVal = obj.value(QStringLiteral("error"));
    if (!errVal.isObject()) {
        return std::nullopt;
    }
    const QJsonObject errObj = errVal.toObject();
    if (!errObj.value(QStringLiteral("code")).isString() || !errObj.value(QStringLiteral("message")).isString()) {
        return std::nullopt;
    }
    resp.errorCode = errObj.value(QStringLiteral("code")).toString();
    resp.errorMessage = errObj.value(QStringLiteral("message")).toString();
    resp.errorDetails = errObj.value(QStringLiteral("details")).toObject();
    return resp;
}

class BackendAdapter {
public:
    virtual ~BackendAdapter() = default;

    virtual void invoke(const BackendRequest& request, std::function<void(BackendResponse)> onDone) = 0;
    virtual void cancelActive(std::function<void()> onCleanedUp) = 0;
    [[nodiscard]] virtual bool isBusy() const = 0;
    virtual void setMaxResponseBytes(qint64 maxBytes) = 0;
};

} // namespace zinc::mcp
