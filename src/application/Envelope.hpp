#pragma once

// JSON envelope parse/serialize (docs/application-api.md section 2). Pure: Qt Core only.

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <optional>

#include "application/ApiError.hpp"

namespace zinc::application {

inline constexpr int kApiVersion = 1;

struct ParsedRequest {
    int apiVersion = 0;
    QString id;
    QString method;
    std::optional<QString> workspace;
    QJsonObject params;
};

struct ParseOutcome {
    std::optional<ParsedRequest> request;
    ApiError error;           // set when `request` is empty
    QJsonValue id = QJsonValue::Null;  // the request id when it could be read (for the error response)
};

// Parses one request frame. Does not check apiVersion support (the dispatcher does, because
// api.describe answers any version). Frames over maxFrameBytes are limit-exceeded.
[[nodiscard]] ParseOutcome parseRequest(const QByteArray& frame);
[[nodiscard]] bool isValidRequestId(const QString& id);

struct ResponseEnvelope {
    int apiVersion = kApiVersion;
    QJsonValue id = QJsonValue::Null;
    bool ok = false;
    std::optional<QString> workspace;
    QJsonObject result;
    ApiError error;
};

// `{"apiVersion":..,"id":..,"ok":..,"workspace":..,"result"|"error":..}` with the envelope keys in the
// documented order (Qt's own object order, sorted by key, applies inside result and details).
// `pretty` indents; a compact response has no trailing newline (the caller appends one).
[[nodiscard]] QByteArray serializeResponse(const ResponseEnvelope& response, bool pretty = false);
[[nodiscard]] QJsonObject errorToJson(const ApiError& error);

// Client side: the compact JSON of a request (the inverse of parseRequest).
[[nodiscard]] QByteArray serializeRequest(const ParsedRequest& request);

// Client side: reads a response frame produced by serializeResponse. nullopt when it is not a
// well-formed response (a transport adapter then treats the peer as speaking another protocol).
[[nodiscard]] std::optional<ResponseEnvelope> parseResponse(const QByteArray& frame);

} // namespace zinc::application
