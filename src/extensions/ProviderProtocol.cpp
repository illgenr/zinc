#include "extensions/ProviderProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <cmath>

namespace zinc::extensions {

namespace {

constexpr double kMaxJsonInteger = 9007199254740991.0;

ExtensionError error(const QString& code, const QString& message) {
    return ExtensionError{code, message, {}, 0};
}

std::optional<QJsonObject> parseObject(const QByteArray& json) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    return doc.object();
}

bool hasOnlyKeys(const QJsonObject& object, const QSet<QString>& allowed) {
    const QStringList keys = object.keys();
    return std::all_of(keys.cbegin(), keys.cend(), [&](const QString& k) { return allowed.contains(k); });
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

bool isNonNegativeInt(const QJsonValue& value) {
    return value.isDouble() && value.toDouble() >= 0 && value.toDouble() <= kMaxJsonInteger
           && std::floor(value.toDouble()) == value.toDouble();
}

}  // namespace

QString truncateUtf8(const QString& text, qsizetype maxBytes, bool* cut) {
    const QByteArray bytes = text.toUtf8();
    if (bytes.size() <= maxBytes) {
        if (cut) {
            *cut = false;
        }
        return text;
    }
    qsizetype end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(bytes.at(end)) & 0xC0) == 0x80) {
        --end;  // back up to the start of the character that straddles the limit
    }
    if (cut) {
        *cut = true;
    }
    return QString::fromUtf8(bytes.constData(), end);
}

QByteArray serializeProviderHello(const ProviderHello& hello) {
    QJsonObject object{
        {QStringLiteral("op"), QStringLiteral("hello")},
        {QStringLiteral("protocol"), hello.protocol},
        {QStringLiteral("provider"), hello.provider},
        {QStringLiteral("operations"), QJsonArray::fromStringList(hello.operations)},
    };
    if (hello.maxCodeBytes) {
        object.insert(QStringLiteral("limits"),
                      QJsonObject{{QStringLiteral("maxCodeBytes"), static_cast<double>(*hello.maxCodeBytes)}});
    }
    if (!hello.adapter.isEmpty()) {
        object.insert(QStringLiteral("adapter"), hello.adapter);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Result<ProviderHello, ExtensionError> parseProviderHello(const QByteArray& json,
                                                         const QString& expectedProvider) {
    using R = Result<ProviderHello, ExtensionError>;
    const auto bad = [](const QString& what) {
        return R::err(error(codes::kProtocolError, QStringLiteral("adapter hello is invalid: ") + what));
    };
    const auto root = parseObject(json);
    if (!root) {
        return bad(QStringLiteral("not a JSON object"));
    }
    if (root->value(QStringLiteral("op")).toString() != QLatin1String("hello")) {
        return bad(QStringLiteral("the first frame must be a hello"));
    }
    const QJsonValue protocol = root->value(QStringLiteral("protocol"));
    if (!protocol.isDouble() || protocol.toDouble() != protocol.toInt()) {
        return bad(QStringLiteral("\"protocol\" must be an integer"));
    }
    if (protocol.toInt() != kProviderProtocolVersion) {
        return R::err(error(codes::kUnsupportedProtocol,
                            QStringLiteral("the adapter speaks provider protocol %1; this Zinc supports %2")
                                .arg(protocol.toInt())
                                .arg(kProviderProtocolVersion)));
    }
    if (!hasOnlyKeys(*root, {QStringLiteral("op"), QStringLiteral("protocol"), QStringLiteral("provider"),
                             QStringLiteral("operations"), QStringLiteral("limits"),
                             QStringLiteral("adapter")})) {
        return bad(QStringLiteral("unknown field"));
    }
    ProviderHello hello;
    hello.protocol = protocol.toInt();
    const QJsonValue provider = root->value(QStringLiteral("provider"));
    if (!provider.isString() || provider.toString().isEmpty() || provider.toString().size() > 64) {
        return bad(QStringLiteral("\"provider\" must be a string"));
    }
    hello.provider = provider.toString();
    if (!expectedProvider.isEmpty() && hello.provider != expectedProvider) {
        return bad(QStringLiteral("it names provider \"%1\", expected \"%2\"")
                       .arg(hello.provider, expectedProvider));
    }
    const QJsonValue operations = root->value(QStringLiteral("operations"));
    if (!operations.isArray() || operations.toArray().size() > limits::kMaxProviderOperations) {
        return bad(QStringLiteral("\"operations\" must be a short array of strings"));
    }
    for (const QJsonValue& op : operations.toArray()) {
        if (!op.isString() || op.toString().size() > 32) {
            return bad(QStringLiteral("\"operations\" must hold strings"));
        }
        hello.operations.append(op.toString());
    }
    if (!hello.operations.contains(QLatin1String("eval"))) {
        return bad(QStringLiteral("it does not offer the \"eval\" operation"));
    }
    if (const QJsonValue lim = root->value(QStringLiteral("limits")); !lim.isUndefined()) {
        if (!lim.isObject() || !hasOnlyKeys(lim.toObject(), {QStringLiteral("maxCodeBytes")})) {
            return bad(QStringLiteral("\"limits\" holds only maxCodeBytes"));
        }
        const QJsonValue max = lim.toObject().value(QStringLiteral("maxCodeBytes"));
        if (!max.isUndefined()) {
            if (!isNonNegativeInt(max) || max.toDouble() < 1) {
                return bad(QStringLiteral("\"maxCodeBytes\" must be a positive integer"));
            }
            hello.maxCodeBytes = static_cast<qsizetype>(max.toDouble());
        }
    }
    if (const QJsonValue adapter = root->value(QStringLiteral("adapter")); !adapter.isUndefined()) {
        if (!adapter.isString() || adapter.toString().size() > 80) {
            return bad(QStringLiteral("\"adapter\" must be a short string"));
        }
        hello.adapter = adapter.toString();
    }
    return R::ok(hello);
}

QByteArray serializeProviderEval(const ProviderEval& request) {
    return QJsonDocument(QJsonObject{{QStringLiteral("op"), QStringLiteral("eval")},
                                     {QStringLiteral("id"), static_cast<double>(request.id)},
                                     {QStringLiteral("code"), request.code}})
        .toJson(QJsonDocument::Compact);
}

Result<ProviderEval, ExtensionError> parseProviderEval(const QByteArray& json) {
    using R = Result<ProviderEval, ExtensionError>;
    const auto root = parseObject(json);
    const auto id = root ? jsonId(root->value(QStringLiteral("id"))) : std::nullopt;
    if (!root || root->value(QStringLiteral("op")).toString() != QLatin1String("eval") || !id
        || !root->value(QStringLiteral("code")).isString()
        || !hasOnlyKeys(*root, {QStringLiteral("op"), QStringLiteral("id"), QStringLiteral("code")})) {
        return R::err(error(codes::kBadRequest, QStringLiteral("eval request fields are missing or mistyped")));
    }
    return R::ok(ProviderEval{*id, root->value(QStringLiteral("code")).toString()});
}

QByteArray serializeProviderResult(const ReplReply& reply) {
    QJsonObject object{{QStringLiteral("op"), QStringLiteral("result")},
                       {QStringLiteral("id"), static_cast<double>(reply.id)},
                       {QStringLiteral("output"), reply.output}};
    if (reply.value) {
        object.insert(QStringLiteral("value"), *reply.value);
    }
    if (reply.error) {
        QJsonObject err{{QStringLiteral("message"), reply.error->message}};
        if (reply.error->line > 0) {
            err.insert(QStringLiteral("line"), reply.error->line);
        }
        object.insert(QStringLiteral("error"), err);
    }
    if (reply.truncated) {
        object.insert(QStringLiteral("truncated"), true);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Result<ReplReply, ExtensionError> parseProviderResult(const QByteArray& json) {
    using R = Result<ReplReply, ExtensionError>;
    const auto bad = [](const QString& what) {
        return R::err(error(codes::kMalformedResult, QStringLiteral("adapter result is invalid: ") + what));
    };
    const auto root = parseObject(json);
    if (!root) {
        return bad(QStringLiteral("not a JSON object"));
    }
    if (root->value(QStringLiteral("op")).toString() != QLatin1String("result")) {
        return bad(QStringLiteral("expected a result frame"));
    }
    if (!hasOnlyKeys(*root, {QStringLiteral("op"), QStringLiteral("id"), QStringLiteral("output"),
                             QStringLiteral("value"), QStringLiteral("error"), QStringLiteral("truncated")})) {
        return bad(QStringLiteral("unknown field"));
    }
    const auto id = jsonId(root->value(QStringLiteral("id")));
    if (!id) {
        return bad(QStringLiteral("\"id\" must be a non-negative integer"));
    }
    ReplReply reply;
    reply.id = *id;
    bool cutOutput = false;
    bool cutValue = false;
    if (const QJsonValue output = root->value(QStringLiteral("output")); !output.isUndefined()) {
        if (!output.isString()) {
            return bad(QStringLiteral("\"output\" must be a string"));
        }
        reply.output = truncateUtf8(output.toString(), limits::kMaxProviderOutputBytes, &cutOutput);
    }
    if (const QJsonValue value = root->value(QStringLiteral("value")); !value.isUndefined()) {
        if (!value.isString()) {
            return bad(QStringLiteral("\"value\" must be a string"));
        }
        reply.value = truncateUtf8(value.toString(), limits::kMaxProviderValueBytes, &cutValue);
    }
    if (const QJsonValue err = root->value(QStringLiteral("error")); !err.isUndefined()) {
        if (reply.value) {
            return bad(QStringLiteral("a result has an error or a value, not both"));
        }
        const QJsonObject object = err.toObject();
        const QJsonValue message = object.value(QStringLiteral("message"));
        const QJsonValue line = object.value(QStringLiteral("line"));
        if (!err.isObject() || !message.isString()
            || !hasOnlyKeys(object, {QStringLiteral("message"), QStringLiteral("line")})
            || (!line.isUndefined() && !isNonNegativeInt(line))) {
            return bad(QStringLiteral("\"error\" needs a string \"message\" and an optional \"line\""));
        }
        bool cutMessage = false;
        reply.error = ExtensionError{codes::kEvalError,
                                     truncateUtf8(message.toString(), limits::kMaxErrorMessageBytes, &cutMessage),
                                     {},
                                     line.isUndefined() ? 0 : line.toInt()};
        cutOutput = cutOutput || cutMessage;
    }
    if (const QJsonValue t = root->value(QStringLiteral("truncated")); !t.isUndefined()) {
        if (!t.isBool()) {
            return bad(QStringLiteral("\"truncated\" must be a boolean"));
        }
        reply.truncated = t.toBool();
    }
    reply.truncated = reply.truncated || cutOutput || cutValue;
    return R::ok(reply);
}

QString providerFrameOp(const QByteArray& json) {
    const auto root = parseObject(json);
    return root ? root->value(QStringLiteral("op")).toString() : QString();
}

QByteArray serializeProviderAssist(const ReplAssistRequest& request) {
    return QJsonDocument(QJsonObject{{QStringLiteral("op"), assistOpName(request.kind)},
                                     {QStringLiteral("id"), static_cast<double>(request.id)},
                                     {QStringLiteral("code"), request.source},
                                     {QStringLiteral("cursor"), request.cursor}})
        .toJson(QJsonDocument::Compact);
}

Result<ReplAssistRequest, ExtensionError> parseProviderAssist(const QByteArray& json) {
    using R = Result<ReplAssistRequest, ExtensionError>;
    const auto root = parseObject(json);
    if (!root) {
        return R::err(error(codes::kBadRequest, QStringLiteral("not a JSON object")));
    }
    const QString op = root->value(QStringLiteral("op")).toString();
    const auto id = jsonId(root->value(QStringLiteral("id")));
    const QJsonValue code = root->value(QStringLiteral("code"));
    const QJsonValue cursor = root->value(QStringLiteral("cursor"));
    if ((op != kAssistOpComplete && op != kAssistOpHover) || !id || !code.isString()
        || !isNonNegativeInt(cursor)
        || !hasOnlyKeys(*root, {QStringLiteral("op"), QStringLiteral("id"), QStringLiteral("code"),
                                QStringLiteral("cursor")})) {
        return R::err(error(codes::kBadRequest, QStringLiteral("malformed assist request")));
    }
    return R::ok(ReplAssistRequest{*id, op == kAssistOpComplete ? AssistKind::Complete : AssistKind::Hover,
                                   code.toString(), cursor.toInt()});
}

QByteArray serializeProviderAssistReply(const ReplAssistReply& reply) {
    QJsonObject object{{QStringLiteral("op"), reply.kind == AssistKind::Complete
                                                  ? QStringLiteral("completions") : kAssistOpHover},
                       {QStringLiteral("id"), static_cast<double>(reply.wire.id)}};
    if (reply.error) {
        object.insert(QStringLiteral("error"),
                      QJsonObject{{QStringLiteral("message"), reply.error->message}});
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

Result<ReplAssistReply, ExtensionError> parseProviderAssistReply(const QByteArray& json) {
    using R = Result<ReplAssistReply, ExtensionError>;
    const auto bad = [](const QString& what) {
        return R::err(error(codes::kMalformedResult, QStringLiteral("adapter assist reply is invalid: ") + what));
    };
    const auto root = parseObject(json);
    if (!root) {
        return bad(QStringLiteral("not a JSON object"));
    }
    const QString op = root->value(QStringLiteral("op")).toString();
    if (op != QLatin1String("completions") && op != kAssistOpHover) {
        return bad(QStringLiteral("expected a completions or hover frame"));
    }
    const bool complete = op == QLatin1String("completions");
    const QSet<QString> allowed = complete
        ? QSet<QString>{QStringLiteral("op"), QStringLiteral("id"), QStringLiteral("items"),
                        QStringLiteral("error")}
        : QSet<QString>{QStringLiteral("op"), QStringLiteral("id"), QStringLiteral("contents"),
                        QStringLiteral("start"), QStringLiteral("end"), QStringLiteral("error")};
    if (!hasOnlyKeys(*root, allowed)) {
        return bad(QStringLiteral("unknown field"));
    }
    const auto id = jsonId(root->value(QStringLiteral("id")));
    if (!id) {
        return bad(QStringLiteral("\"id\" must be a non-negative integer"));
    }
    ReplAssistReply reply;
    reply.kind = complete ? AssistKind::Complete : AssistKind::Hover;
    reply.wire.id = *id;
    if (const QJsonValue err = root->value(QStringLiteral("error")); !err.isUndefined()) {
        const QJsonValue message = err.toObject().value(QStringLiteral("message"));
        if (!err.isObject() || !message.isString()
            || !hasOnlyKeys(err.toObject(), {QStringLiteral("message")})
            || root->contains(QStringLiteral("items")) || root->contains(QStringLiteral("contents"))) {
            return bad(QStringLiteral("\"error\" needs a string \"message\" and nothing else"));
        }
        reply.error = ExtensionError{codes::kEvalError,
                                     truncateUtf8(message.toString(), 512), {}, 0};
        return R::ok(std::move(reply));
    }
    if (complete && !root->value(QStringLiteral("items")).isArray()) {
        return bad(QStringLiteral("\"items\" must be an array"));
    }
    reply.wire.items = root->value(QStringLiteral("items"));
    reply.wire.contents = root->value(QStringLiteral("contents"));
    reply.wire.start = root->value(QStringLiteral("start"));
    reply.wire.end = root->value(QStringLiteral("end"));
    return R::ok(std::move(reply));
}

}  // namespace zinc::extensions
