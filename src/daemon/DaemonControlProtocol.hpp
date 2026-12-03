#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QtGlobal>

#include <optional>

namespace zinc::daemon {

inline constexpr int kControlProtocolVersion = 1;
inline constexpr qint64 kControlMaxFrameBytes = 1024 * 1024;

struct ControlRequest {
    int version = kControlProtocolVersion;
    QString command;
    QJsonObject params;
};

struct ControlResponse {
    int version = kControlProtocolVersion;
    bool ok = false;
    QJsonObject result;
    QString errorCode;
    QString errorMessage;
};

[[nodiscard]] std::optional<ControlRequest> parseControlRequest(const QByteArray& bytes, QString* error = nullptr);
[[nodiscard]] QByteArray serializeControlRequest(const ControlRequest& request);

[[nodiscard]] std::optional<ControlResponse> parseControlResponse(const QByteArray& bytes, QString* error = nullptr);
[[nodiscard]] QByteArray serializeControlResponse(const ControlResponse& response, bool pretty = false);

} // namespace zinc::daemon
