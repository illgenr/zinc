#include "extensions/ReplProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace zinc::extensions {

namespace {

// Largest integer a JSON double carries exactly.
constexpr double kMaxJsonInteger = 9007199254740991.0;

qsizetype utf8Size(const QString& text) {
    return text.toUtf8().size();
}

bool hasOnlyKeys(const QJsonObject& object, const QSet<QString>& allowed) {
    const QStringList keys = object.keys();
    return std::all_of(keys.cbegin(), keys.cend(),
                       [&](const QString& key) { return allowed.contains(key); });
}

std::optional<quint64> jsonId(const QJsonValue& value) {
    if (!value.isDouble()) {
        return std::nullopt;
    }
    const double d = value.toDouble();
    if (d < 0 || d > kMaxJsonInteger || std::floor(d) != d) {
        return std::nullopt;
    }
    return static_cast<quint64>(d);
}

bool isProtocolVersion(const QJsonValue& value) {
    return value.isDouble() && value.toDouble() == kProtocolVersion;
}

std::optional<QJsonObject> parseObject(const QByteArray& json) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    return doc.object();
}

ExtensionError error(const QString& code, const QString& message) {
    return ExtensionError{code, message, {}, 0};
}

const QRegularExpression& errorCodePattern() {
    static const QRegularExpression pattern(QStringLiteral("^[a-z][a-z-]{0,63}$"));
    return pattern;
}

std::optional<ExtensionError> parseError(const QJsonValue& value) {
    if (!value.isObject()) {
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    const QJsonValue code = object.value(QStringLiteral("code"));
    const QJsonValue message = object.value(QStringLiteral("message"));
    const QJsonValue line = object.value(QStringLiteral("line"));
    const bool shapeOk =
        hasOnlyKeys(object, {QStringLiteral("code"), QStringLiteral("message"),
                             QStringLiteral("line")})
        && code.isString() && errorCodePattern().match(code.toString()).hasMatch()
        && message.isString() && utf8Size(message.toString()) <= limits::kMaxErrorMessageBytes
        && (line.isUndefined()
            || (line.isDouble() && line.toDouble() >= 0 && line.toDouble() == line.toInt()));
    if (!shapeOk) {
        return std::nullopt;
    }
    return ExtensionError{code.toString(), message.toString(), {}, line.toInt()};
}

}  // namespace

QByteArray serializeReplRequest(const ReplRequest& request) {
    const QJsonObject object{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("op"), QStringLiteral("eval")},
        {QStringLiteral("id"), static_cast<double>(request.id)},
        {QStringLiteral("source"), request.source},
        {QStringLiteral("timeoutMs"), request.timeoutMs},
    };
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

namespace {

Result<ReplInitRequest, ExtensionError> parseInitRequestObject(const QJsonObject& root) {
    using R = Result<ReplInitRequest, ExtensionError>;
    const auto id = jsonId(root.value(QStringLiteral("id")));
    const QJsonValue path = root.value(QStringLiteral("path"));
    if (!id || !path.isString() || path.toString().isEmpty()
        || utf8Size(path.toString()) > limits::kMaxInitPathBytes
        || !hasOnlyKeys(root, {QStringLiteral("protocol"), QStringLiteral("op"),
                               QStringLiteral("id"), QStringLiteral("path")})) {
        return R::err(error(codes::kBadRequest,
                            QStringLiteral("init request fields are missing or mistyped")));
    }
    return R::ok(ReplInitRequest{*id, path.toString()});
}

}  // namespace

QString assistOpName(AssistKind kind) {
    return kind == AssistKind::Complete ? kAssistOpComplete : kAssistOpHover;
}

namespace {

std::optional<AssistKind> assistKindOf(const QString& op) {
    if (op == kAssistOpComplete) return AssistKind::Complete;
    if (op == kAssistOpHover) return AssistKind::Hover;
    return std::nullopt;
}

Result<ReplAssistRequest, ExtensionError> parseAssistRequestObject(const QJsonObject& root,
                                                                   AssistKind kind) {
    using R = Result<ReplAssistRequest, ExtensionError>;
    const auto id = jsonId(root.value(QStringLiteral("id")));
    const QJsonValue source = root.value(QStringLiteral("source"));
    const QJsonValue cursor = root.value(QStringLiteral("cursor"));
    if (!id || !source.isString() || !cursor.isDouble() || cursor.toDouble() < 0
        || cursor.toDouble() != cursor.toInt()
        || !hasOnlyKeys(root, {QStringLiteral("protocol"), QStringLiteral("op"), QStringLiteral("id"),
                               QStringLiteral("source"), QStringLiteral("cursor")})) {
        return R::err(error(codes::kBadRequest,
                            QStringLiteral("assist request fields are missing or mistyped")));
    }
    if (utf8Size(source.toString()) > limits::kMaxReplSourceBytes) {
        return R::err(error(codes::kBadRequest, QStringLiteral("source exceeds the size limit")));
    }
    return R::ok(ReplAssistRequest{*id, kind, source.toString(), cursor.toInt()});
}

}  // namespace

QByteArray serializeReplAssistRequest(const ReplAssistRequest& request) {
    return QJsonDocument(QJsonObject{{QStringLiteral("protocol"), kProtocolVersion},
                                     {QStringLiteral("op"), assistOpName(request.kind)},
                                     {QStringLiteral("id"), static_cast<double>(request.id)},
                                     {QStringLiteral("source"), request.source},
                                     {QStringLiteral("cursor"), request.cursor}})
        .toJson(QJsonDocument::Compact);
}

QByteArray serializeReplAssistReply(const ReplAssistReply& reply) {
    QJsonObject object{{QStringLiteral("protocol"), kProtocolVersion},
                       {QStringLiteral("op"), assistOpName(reply.kind)},
                       {QStringLiteral("id"), static_cast<double>(reply.wire.id)},
                       {QStringLiteral("ok"), reply.ok()}};
    if (reply.error) {
        object.insert(QStringLiteral("error"),
                      QJsonObject{{QStringLiteral("code"), reply.error->code},
                                  {QStringLiteral("message"), reply.error->message}});
    } else if (reply.kind == AssistKind::Complete) {
        object.insert(QStringLiteral("items"),
                      reply.wire.items.isUndefined() ? QJsonValue(QJsonArray()) : reply.wire.items);
    } else {
        for (const auto& [key, value] : {std::pair{"contents", reply.wire.contents},
                                         std::pair{"start", reply.wire.start},
                                         std::pair{"end", reply.wire.end}}) {
            if (!value.isUndefined()) {
                object.insert(QLatin1String(key), value);
            }
        }
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Result<ReplAssistReply, ExtensionError> parseReplAssistReply(const QByteArray& json) {
    using R = Result<ReplAssistReply, ExtensionError>;
    const auto malformed = [](const QString& message) {
        return R::err(error(codes::kMalformedResult, message));
    };
    const auto root = parseObject(json);
    if (!root || !isProtocolVersion(root->value(QStringLiteral("protocol")))) {
        return malformed(QStringLiteral("assist reply is not a protocol 1 object"));
    }
    const auto kind = assistKindOf(root->value(QStringLiteral("op")).toString());
    const auto id = jsonId(root->value(QStringLiteral("id")));
    const QJsonValue ok = root->value(QStringLiteral("ok"));
    if (!kind || !id || !ok.isBool()) {
        return malformed(QStringLiteral("assist reply envelope is malformed"));
    }
    ReplAssistReply reply;
    reply.kind = *kind;
    reply.wire.id = *id;
    if (!ok.toBool()) {
        const auto e = hasOnlyKeys(*root, {QStringLiteral("protocol"), QStringLiteral("op"),
                                           QStringLiteral("id"), QStringLiteral("ok"),
                                           QStringLiteral("error")})
                           ? parseError(root->value(QStringLiteral("error")))
                           : std::nullopt;
        if (!e) {
            return malformed(QStringLiteral("assist error must be {code, message}"));
        }
        reply.error = *e;
        return R::ok(std::move(reply));
    }
    const QSet<QString> allowed = *kind == AssistKind::Complete
        ? QSet<QString>{QStringLiteral("protocol"), QStringLiteral("op"), QStringLiteral("id"),
                        QStringLiteral("ok"), QStringLiteral("items")}
        : QSet<QString>{QStringLiteral("protocol"), QStringLiteral("op"), QStringLiteral("id"),
                        QStringLiteral("ok"), QStringLiteral("contents"), QStringLiteral("start"),
                        QStringLiteral("end")};
    if (!hasOnlyKeys(*root, allowed)) {
        return malformed(QStringLiteral("assist reply has unexpected fields"));
    }
    reply.wire.items = root->value(QStringLiteral("items"));
    reply.wire.contents = root->value(QStringLiteral("contents"));
    reply.wire.start = root->value(QStringLiteral("start"));
    reply.wire.end = root->value(QStringLiteral("end"));
    return R::ok(std::move(reply));
}

Result<ReplMessage, ExtensionError> parseReplMessage(const QByteArray& json) {
    using R = Result<ReplMessage, ExtensionError>;
    const auto root = parseObject(json);
    if (root && isProtocolVersion(root->value(QStringLiteral("protocol")))) {
        if (const auto kind = assistKindOf(root->value(QStringLiteral("op")).toString())) {
            auto assist = parseAssistRequestObject(*root, *kind);
            if (assist.is_err()) {
                return R::err(assist.unwrap_err());
            }
            return R::ok(ReplMessage{std::move(assist).unwrap()});
        }
    }
    if (root && isProtocolVersion(root->value(QStringLiteral("protocol")))
        && root->value(QStringLiteral("op")).toString() == QLatin1String("init")) {
        auto init = parseInitRequestObject(*root);
        if (init.is_err()) {
            return R::err(init.unwrap_err());
        }
        return R::ok(ReplMessage{std::move(init).unwrap()});
    }
    if (root && isProtocolVersion(root->value(QStringLiteral("protocol")))
        && root->value(QStringLiteral("op")).toString() == QLatin1String("apiReply")) {
        auto apiReply = parseReplApiReply(json);
        if (apiReply.is_err()) {
            return R::err(apiReply.unwrap_err());
        }
        return R::ok(ReplMessage{std::move(apiReply).unwrap()});
    }
    auto eval = parseReplRequest(json);
    if (eval.is_err()) {
        return R::err(eval.unwrap_err());
    }
    return R::ok(ReplMessage{std::move(eval).unwrap()});
}

// ---- Application API frames ---------------------------------------------------------------------

QByteArray serializeReplApiRequest(const ReplApiRequest& request) {
    return QJsonDocument(QJsonObject{{QStringLiteral("protocol"), kProtocolVersion},
                                     {QStringLiteral("op"), QStringLiteral("apiRequest")},
                                     {QStringLiteral("apiId"), static_cast<double>(request.apiId)},
                                     {QStringLiteral("method"), request.method},
                                     {QStringLiteral("params"), request.params}})
        .toJson(QJsonDocument::Compact);
}

Result<ReplApiRequest, ExtensionError> parseReplApiRequest(const QByteArray& json) {
    using R = Result<ReplApiRequest, ExtensionError>;
    const auto root = parseObject(json);
    if (!root || !isProtocolVersion(root->value(QStringLiteral("protocol")))
        || root->value(QStringLiteral("op")).toString() != QLatin1String("apiRequest")) {
        return R::err(error(codes::kProtocolError, QStringLiteral("not an application API request")));
    }
    const auto apiId = jsonId(root->value(QStringLiteral("apiId")));
    const QJsonValue method = root->value(QStringLiteral("method"));
    const QJsonValue params = root->value(QStringLiteral("params"));
    if (!hasOnlyKeys(*root, {QStringLiteral("protocol"), QStringLiteral("op"), QStringLiteral("apiId"),
                             QStringLiteral("method"), QStringLiteral("params")})
        || !apiId || *apiId == 0 || !method.isString() || method.toString().isEmpty()
        || utf8Size(method.toString()) > 128 || !params.isObject()) {
        return R::err(error(codes::kMalformedResult, QStringLiteral("malformed application API request")));
    }
    return R::ok(ReplApiRequest{*apiId, method.toString(), params.toObject()});
}

QByteArray serializeReplApiReply(const ReplApiReply& reply) {
    QJsonObject object{{QStringLiteral("protocol"), kProtocolVersion},
                       {QStringLiteral("op"), QStringLiteral("apiReply")},
                       {QStringLiteral("apiId"), static_cast<double>(reply.apiId)},
                       {QStringLiteral("ok"), reply.ok}};
    object.insert(reply.ok ? QStringLiteral("result") : QStringLiteral("error"),
                  reply.ok ? reply.result : reply.error);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Result<ReplApiReply, ExtensionError> parseReplApiReply(const QByteArray& json) {
    using R = Result<ReplApiReply, ExtensionError>;
    const auto root = parseObject(json);
    if (!root || !isProtocolVersion(root->value(QStringLiteral("protocol")))
        || root->value(QStringLiteral("op")).toString() != QLatin1String("apiReply")) {
        return R::err(error(codes::kProtocolError, QStringLiteral("not an application API reply")));
    }
    const auto apiId = jsonId(root->value(QStringLiteral("apiId")));
    const QJsonValue ok = root->value(QStringLiteral("ok"));
    if (!apiId || !ok.isBool()) {
        return R::err(error(codes::kMalformedResult, QStringLiteral("malformed application API reply")));
    }
    const QString payloadKey = ok.toBool() ? QStringLiteral("result") : QStringLiteral("error");
    if (!hasOnlyKeys(*root, {QStringLiteral("protocol"), QStringLiteral("op"), QStringLiteral("apiId"),
                             QStringLiteral("ok"), payloadKey})
        || !root->value(payloadKey).isObject()) {
        return R::err(error(codes::kMalformedResult, QStringLiteral("malformed application API reply")));
    }
    ReplApiReply reply;
    reply.apiId = *apiId;
    reply.ok = ok.toBool();
    (reply.ok ? reply.result : reply.error) = root->value(payloadKey).toObject();
    return R::ok(std::move(reply));
}

bool isReplApiRequest(const QByteArray& json) {
    const auto root = parseObject(json);
    return root && root->value(QStringLiteral("op")).toString() == QLatin1String("apiRequest");
}

QByteArray serializeReplInitRequest(const ReplInitRequest& request) {
    return QJsonDocument(QJsonObject{{QStringLiteral("protocol"), kProtocolVersion},
                                     {QStringLiteral("op"), QStringLiteral("init")},
                                     {QStringLiteral("id"), static_cast<double>(request.id)},
                                     {QStringLiteral("path"), request.path}})
        .toJson(QJsonDocument::Compact);
}

QByteArray serializeReplInitReply(const ReplInitReply& reply) {
    QJsonObject object{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("op"), QStringLiteral("init")},
        {QStringLiteral("id"), static_cast<double>(reply.id)},
        {QStringLiteral("ok"), reply.ok()},
        {QStringLiteral("output"), reply.output},
    };
    if (reply.error) {
        QJsonObject e{{QStringLiteral("code"), reply.error->code},
                      {QStringLiteral("message"), reply.error->message}};
        if (reply.error->line > 0) {
            e.insert(QStringLiteral("line"), reply.error->line);
        }
        object.insert(QStringLiteral("error"), e);
    }
    if (reply.truncated) {
        object.insert(QStringLiteral("truncated"), true);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Result<ReplInitReply, ExtensionError> parseReplInitReply(const QByteArray& json) {
    using R = Result<ReplInitReply, ExtensionError>;
    const auto malformed = [](const QString& message) {
        return R::err(error(codes::kMalformedResult, message));
    };
    const auto root = parseObject(json);
    if (!root) {
        return malformed(QStringLiteral("init reply is not a JSON object"));
    }
    if (!hasOnlyKeys(*root, {QStringLiteral("protocol"), QStringLiteral("op"),
                             QStringLiteral("id"), QStringLiteral("ok"),
                             QStringLiteral("output"), QStringLiteral("error"),
                             QStringLiteral("truncated")})) {
        return malformed(QStringLiteral("init reply has unexpected fields"));
    }
    if (!isProtocolVersion(root->value(QStringLiteral("protocol")))) {
        return R::err(error(codes::kProtocolError, QStringLiteral("unsupported protocol version")));
    }
    const auto id = jsonId(root->value(QStringLiteral("id")));
    const QJsonValue ok = root->value(QStringLiteral("ok"));
    const QJsonValue output = root->value(QStringLiteral("output"));
    const QJsonValue truncated = root->value(QStringLiteral("truncated"));
    if (root->value(QStringLiteral("op")).toString() != QLatin1String("init") || !id
        || !ok.isBool() || !output.isString()
        || !(truncated.isUndefined() || truncated.isBool())
        || utf8Size(output.toString()) > limits::kMaxReplOutputBytes) {
        return malformed(QStringLiteral("init reply envelope is malformed"));
    }
    ReplInitReply reply;
    reply.id = *id;
    reply.output = output.toString();
    reply.truncated = truncated.toBool(false);
    if (ok.toBool()) {
        if (root->contains(QStringLiteral("error"))) {
            return malformed(QStringLiteral("successful init reply has an error"));
        }
        return R::ok(std::move(reply));
    }
    const auto e = parseError(root->value(QStringLiteral("error")));
    if (!e) {
        return malformed(QStringLiteral("error must be {code, message, line?}"));
    }
    reply.error = *e;
    return R::ok(std::move(reply));
}

Result<ReplRequest, ExtensionError> parseReplRequest(const QByteArray& json) {
    using R = Result<ReplRequest, ExtensionError>;
    const auto root = parseObject(json);
    if (!root) {
        return R::err(error(codes::kBadRequest, QStringLiteral("request is not a JSON object")));
    }
    if (!isProtocolVersion(root->value(QStringLiteral("protocol")))) {
        return R::err(error(codes::kBadRequest, QStringLiteral("unsupported protocol version")));
    }
    if (root->value(QStringLiteral("op")).toString() != QLatin1String("eval")) {
        return R::err(error(codes::kBadRequest, QStringLiteral("unknown request op")));
    }
    const auto id = jsonId(root->value(QStringLiteral("id")));
    const QJsonValue source = root->value(QStringLiteral("source"));
    const QJsonValue timeout = root->value(QStringLiteral("timeoutMs"));
    if (!id || !source.isString() || !timeout.isDouble()) {
        return R::err(error(codes::kBadRequest,
                            QStringLiteral("request fields are missing or mistyped")));
    }
    if (utf8Size(source.toString()) > limits::kMaxReplSourceBytes) {
        return R::err(error(codes::kBadRequest, QStringLiteral("source exceeds the size limit")));
    }
    return R::ok(ReplRequest{*id, source.toString(),
                             timeout.toInt() == limits::kUnlimitedTimeoutMs
                                 ? limits::kUnlimitedTimeoutMs
                                 : std::clamp(timeout.toInt(), 1, limits::kMaxTimeoutMs)});
}

QByteArray serializeReplReply(const ReplReply& reply) {
    QJsonObject object{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("id"), static_cast<double>(reply.id)},
        {QStringLiteral("ok"), reply.ok()},
        {QStringLiteral("output"), reply.output},
    };
    if (reply.value) {
        object.insert(QStringLiteral("value"), *reply.value);
    }
    if (reply.error) {
        QJsonObject e{{QStringLiteral("code"), reply.error->code},
                      {QStringLiteral("message"), reply.error->message}};
        if (reply.error->line > 0) {
            e.insert(QStringLiteral("line"), reply.error->line);
        }
        object.insert(QStringLiteral("error"), e);
    }
    if (reply.truncated) {
        object.insert(QStringLiteral("truncated"), true);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Result<ReplReply, ExtensionError> parseReplReply(const QByteArray& json) {
    using R = Result<ReplReply, ExtensionError>;
    const auto malformed = [](const QString& message) {
        return R::err(error(codes::kMalformedResult, message));
    };
    const auto root = parseObject(json);
    if (!root) {
        return malformed(QStringLiteral("reply is not a JSON object"));
    }
    if (!hasOnlyKeys(*root, {QStringLiteral("protocol"), QStringLiteral("id"), QStringLiteral("ok"),
                             QStringLiteral("output"), QStringLiteral("value"),
                             QStringLiteral("error"), QStringLiteral("truncated")})) {
        return malformed(QStringLiteral("reply has unexpected fields"));
    }
    if (!isProtocolVersion(root->value(QStringLiteral("protocol")))) {
        return R::err(error(codes::kProtocolError, QStringLiteral("unsupported protocol version")));
    }
    const auto id = jsonId(root->value(QStringLiteral("id")));
    const QJsonValue ok = root->value(QStringLiteral("ok"));
    const QJsonValue output = root->value(QStringLiteral("output"));
    const QJsonValue value = root->value(QStringLiteral("value"));
    const QJsonValue truncated = root->value(QStringLiteral("truncated"));
    if (!id || !ok.isBool() || !output.isString()
        || !(value.isUndefined() || value.isString())
        || !(truncated.isUndefined() || truncated.isBool())) {
        return malformed(QStringLiteral("reply envelope is malformed"));
    }
    if (utf8Size(output.toString()) > limits::kMaxReplOutputBytes
        || utf8Size(value.toString()) > limits::kMaxReplValueBytes) {
        return malformed(QStringLiteral("reply exceeds the size limits"));
    }
    ReplReply reply;
    reply.id = *id;
    reply.output = output.toString();
    reply.truncated = truncated.toBool(false);
    if (ok.toBool()) {
        if (root->contains(QStringLiteral("error"))) {
            return malformed(QStringLiteral("successful reply has an error"));
        }
        if (value.isString()) {
            reply.value = value.toString();
        }
        return R::ok(std::move(reply));
    }
    if (!value.isUndefined()) {
        return malformed(QStringLiteral("failed reply has a value"));
    }
    const auto e = parseError(root->value(QStringLiteral("error")));
    if (!e) {
        return malformed(QStringLiteral("error must be {code, message, line?}"));
    }
    reply.error = *e;
    return R::ok(std::move(reply));
}

}  // namespace zinc::extensions
