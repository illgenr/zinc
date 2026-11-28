#include "extensions/LanguageServiceProtocol.hpp"

#include <QCryptographicHash>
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

bool isNonNegativeInt(const QJsonValue& value) {
    return value.isDouble() && value.toDouble() >= 0 && value.toDouble() <= kMaxJsonInteger
           && std::floor(value.toDouble()) == value.toDouble();
}

QString opName(AssistKind kind) {
    return kind == AssistKind::Complete ? QStringLiteral("complete") : QStringLiteral("hover");
}

}  // namespace

bool ServiceHello::offers(AssistKind kind) const {
    return operations.contains(opName(kind));
}

QByteArray serializeServiceHello(const ServiceHello& hello) {
    QJsonObject object{
        {QStringLiteral("op"), QStringLiteral("hello")},
        {QStringLiteral("protocol"), hello.protocol},
        {QStringLiteral("service"), hello.service},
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

Result<ServiceHello, ExtensionError> parseServiceHello(const QByteArray& json, const QString& expectedService) {
    using R = Result<ServiceHello, ExtensionError>;
    const auto bad = [](const QString& what) {
        return R::err(error(codes::kProtocolError, QStringLiteral("service hello is invalid: ") + what));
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
    if (protocol.toInt() != kServiceProtocolVersion) {
        return R::err(error(codes::kUnsupportedProtocol,
                            QStringLiteral("the service speaks protocol %1; this Zinc supports %2")
                                .arg(protocol.toInt())
                                .arg(kServiceProtocolVersion)));
    }
    if (!hasOnlyKeys(*root, {QStringLiteral("op"), QStringLiteral("protocol"), QStringLiteral("service"),
                             QStringLiteral("operations"), QStringLiteral("limits"),
                             QStringLiteral("adapter")})) {
        return bad(QStringLiteral("unknown field"));
    }
    ServiceHello hello;
    const QJsonValue service = root->value(QStringLiteral("service"));
    if (!service.isString() || service.toString().isEmpty() || service.toString().size() > 64) {
        return bad(QStringLiteral("\"service\" must be a string"));
    }
    hello.service = service.toString();
    if (!expectedService.isEmpty() && hello.service != expectedService) {
        return bad(QStringLiteral("it names service \"%1\", expected \"%2\"").arg(hello.service, expectedService));
    }
    const QJsonValue operations = root->value(QStringLiteral("operations"));
    if (!operations.isArray() || operations.toArray().size() > limits::kMaxProviderOperations) {
        return bad(QStringLiteral("\"operations\" must be a short array of strings"));
    }
    for (const QJsonValue& op : operations.toArray()) {
        if (!op.isString() || op.toString().size() > 32) {
            return bad(QStringLiteral("\"operations\" must hold strings"));
        }
        if ((op.toString() == QLatin1String("complete") || op.toString() == QLatin1String("hover"))
            && !hello.operations.contains(op.toString())) {
            hello.operations.append(op.toString());
        }
    }
    if (hello.operations.isEmpty()) {
        return bad(QStringLiteral("it offers neither \"complete\" nor \"hover\""));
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
        if (!adapter.isString()) {
            return bad(QStringLiteral("\"adapter\" must be a string"));
        }
        hello.adapter = truncateUtf8(adapter.toString(), 128);
    }
    hello.protocol = protocol.toInt();
    return R::ok(std::move(hello));
}

QByteArray serializeServiceQuery(const ServiceQuery& query) {
    return QJsonDocument(QJsonObject{
                             {QStringLiteral("op"), opName(query.kind)},
                             {QStringLiteral("id"), static_cast<double>(query.id)},
                             {QStringLiteral("doc"), query.doc},
                             {QStringLiteral("fence"), query.fence},
                             {QStringLiteral("code"), query.code},
                             {QStringLiteral("cursor"), query.cursor},
                         })
        .toJson(QJsonDocument::Compact);
}

Result<ServiceQuery, ExtensionError> parseServiceQuery(const QByteArray& json) {
    using R = Result<ServiceQuery, ExtensionError>;
    const auto bad = [](const QString& what) {
        return R::err(error(codes::kBadRequest, QStringLiteral("service query is invalid: ") + what));
    };
    const auto root = parseObject(json);
    if (!root) {
        return bad(QStringLiteral("not a JSON object"));
    }
    const QString op = root->value(QStringLiteral("op")).toString();
    if (op != QLatin1String("complete") && op != QLatin1String("hover")) {
        return bad(QStringLiteral("unknown op"));
    }
    if (!hasOnlyKeys(*root, {QStringLiteral("op"), QStringLiteral("id"), QStringLiteral("doc"),
                             QStringLiteral("fence"), QStringLiteral("code"), QStringLiteral("cursor")})) {
        return bad(QStringLiteral("unknown field"));
    }
    ServiceQuery query;
    query.kind = op == QLatin1String("complete") ? AssistKind::Complete : AssistKind::Hover;
    if (!isNonNegativeInt(root->value(QStringLiteral("id"))) || !isNonNegativeInt(root->value(QStringLiteral("cursor")))
        || !root->value(QStringLiteral("doc")).isString() || !root->value(QStringLiteral("fence")).isString()
        || !root->value(QStringLiteral("code")).isString()) {
        return bad(QStringLiteral("wrong field types"));
    }
    query.id = static_cast<quint64>(root->value(QStringLiteral("id")).toDouble());
    query.doc = root->value(QStringLiteral("doc")).toString();
    query.fence = root->value(QStringLiteral("fence")).toString();
    query.code = root->value(QStringLiteral("code")).toString();
    query.cursor = root->value(QStringLiteral("cursor")).toInt();
    if (!isValidServiceDocId(query.doc)) {
        return bad(QStringLiteral("invalid doc"));
    }
    return R::ok(std::move(query));
}

QByteArray serializeServiceClose(const QString& doc) {
    return QJsonDocument(QJsonObject{{QStringLiteral("op"), QStringLiteral("close")},
                                     {QStringLiteral("doc"), doc}})
        .toJson(QJsonDocument::Compact);
}

QByteArray serializeServiceShutdown() {
    return QJsonDocument(QJsonObject{{QStringLiteral("op"), QStringLiteral("shutdown")}})
        .toJson(QJsonDocument::Compact);
}

bool isValidServiceDocId(const QString& doc) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    return doc.size() <= limits::kServiceDocIdMaxChars && pattern.match(doc).hasMatch();
}

QString serviceDocId(const QString& ownerKey, const QString& blockId) {
    const QByteArray bytes = (ownerKey + QLatin1Char('|') + blockId).toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(32));
}

QString fenceOfProviderId(const QString& providerId) {
    if (providerId == QLatin1String("biwa")) {
        return QStringLiteral("zinc-repl");
    }
    if (providerId == QLatin1String("gambit")) {
        return QStringLiteral("zinc-repl-gambit");
    }
    return QStringLiteral("zinc-repl:") + providerId;
}

Result<ReplAssistReply, ExtensionError> parseServiceReply(const QByteArray& json) {
    return parseProviderAssistReply(json);
}

std::optional<quint64> serviceFrameId(const QByteArray& json) {
    const auto root = parseObject(json);
    if (!root || !isNonNegativeInt(root->value(QStringLiteral("id")))) {
        return std::nullopt;
    }
    return static_cast<quint64>(root->value(QStringLiteral("id")).toDouble());
}

QString serviceFrameOp(const QByteArray& json) {
    const auto root = parseObject(json);
    return root ? root->value(QStringLiteral("op")).toString() : QString();
}

bool isNotJsonObject(const QByteArray& json) {
    return !parseObject(json).has_value();
}

}  // namespace zinc::extensions
