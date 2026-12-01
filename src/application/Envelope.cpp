#include "application/Envelope.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QStringList>

#include "application/Limits.hpp"

namespace zinc::application {

namespace {

ParseOutcome rejected(ErrorCode code, const QString& message, QJsonObject details = {}, QJsonValue id = QJsonValue::Null) {
    ParseOutcome out;
    out.error = makeError(code, message, std::move(details));
    out.id = std::move(id);
    return out;
}

QString compactValue(const QJsonValue& value) {
    const auto text = QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
    return text.mid(1, text.size() - 2);
}

QString indentContinuation(QString text, const QString& pad) {
    text.replace(QLatin1Char('\n'), QLatin1Char('\n') + pad);
    return text;
}

QString prettyValue(const QJsonValue& value) {
    auto text = QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Indented)).trimmed();
    // "[\n    <value>\n]" -> "<value>" with the value's own lines de-indented by one level.
    QStringList lines = text.split(QLatin1Char('\n'));
    lines.removeFirst();
    lines.removeLast();
    for (auto& line : lines) {
        if (line.startsWith(QStringLiteral("    "))) line.remove(0, 4);
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

bool isValidRequestId(const QString& id) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9._:-]{1,128}$"));
    return pattern.match(id).hasMatch();
}

ParseOutcome parseRequest(const QByteArray& frame) {
    if (frame.size() > limits::kMaxFrameBytes) {
        return rejected(ErrorCode::LimitExceeded, QStringLiteral("Request is larger than the frame limit"),
                        QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxFrameBytes")},
                                    {QStringLiteral("max"), limits::kMaxFrameBytes},
                                    {QStringLiteral("actual"), static_cast<qint64>(frame.size())}});
    }
    if (frame.trimmed().isEmpty()) {
        return rejected(ErrorCode::InvalidRequest, QStringLiteral("Request is empty"));
    }
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(frame, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return rejected(ErrorCode::InvalidRequest, QStringLiteral("Request is not valid JSON"));
    }
    if (!doc.isObject()) {
        return rejected(ErrorCode::InvalidRequest, QStringLiteral("Request must be a JSON object"));
    }
    const auto obj = doc.object();

    // The id is echoed in every later error, so read it first when it is usable.
    QJsonValue echoId = QJsonValue::Null;
    if (obj.value(QStringLiteral("id")).isString() && isValidRequestId(obj.value(QStringLiteral("id")).toString())) {
        echoId = obj.value(QStringLiteral("id"));
    }
    const auto invalid = [&](const QString& field, const QString& message) {
        return rejected(ErrorCode::InvalidRequest, message, QJsonObject{{QStringLiteral("field"), field}}, echoId);
    };

    static const QStringList known{QStringLiteral("apiVersion"), QStringLiteral("id"), QStringLiteral("method"),
                                   QStringLiteral("workspace"), QStringLiteral("params")};
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (!known.contains(it.key())) return invalid(it.key(), QStringLiteral("Unknown request field '%1'").arg(it.key()));
    }

    ParsedRequest req;
    const auto version = obj.value(QStringLiteral("apiVersion"));
    if (!obj.contains(QStringLiteral("apiVersion"))) return invalid(QStringLiteral("apiVersion"), QStringLiteral("Missing 'apiVersion'"));
    if (!version.isDouble() || version.toDouble() != static_cast<double>(static_cast<int>(version.toDouble()))) {
        return invalid(QStringLiteral("apiVersion"), QStringLiteral("'apiVersion' must be an integer"));
    }
    req.apiVersion = static_cast<int>(version.toDouble());

    if (!obj.contains(QStringLiteral("id"))) return invalid(QStringLiteral("id"), QStringLiteral("Missing 'id'"));
    if (!obj.value(QStringLiteral("id")).isString() || echoId.isNull()) {
        return invalid(QStringLiteral("id"), QStringLiteral("'id' must be 1 to 128 characters of [A-Za-z0-9._:-]"));
    }
    req.id = obj.value(QStringLiteral("id")).toString();

    if (!obj.contains(QStringLiteral("method"))) return invalid(QStringLiteral("method"), QStringLiteral("Missing 'method'"));
    if (!obj.value(QStringLiteral("method")).isString() || obj.value(QStringLiteral("method")).toString().isEmpty()) {
        return invalid(QStringLiteral("method"), QStringLiteral("'method' must be a non-empty string"));
    }
    req.method = obj.value(QStringLiteral("method")).toString();

    if (obj.contains(QStringLiteral("workspace"))) {
        const auto ws = obj.value(QStringLiteral("workspace"));
        if (!ws.isString() || ws.toString().isEmpty() || ws.toString().toUtf8().size() > limits::kMaxIdentifierBytes) {
            return invalid(QStringLiteral("workspace"), QStringLiteral("'workspace' must be a non-empty string of at most 128 bytes"));
        }
        req.workspace = ws.toString();
    }
    if (obj.contains(QStringLiteral("params"))) {
        if (!obj.value(QStringLiteral("params")).isObject()) {
            return invalid(QStringLiteral("params"), QStringLiteral("'params' must be an object"));
        }
        req.params = obj.value(QStringLiteral("params")).toObject();
    }
    ParseOutcome ok;
    ok.id = echoId;
    ok.request = std::move(req);
    return ok;
}

QJsonObject errorToJson(const ApiError& error) {
    return QJsonObject{{QStringLiteral("code"), codeString(error.code)},
                       {QStringLiteral("message"), error.message},
                       {QStringLiteral("details"), error.details}};
}

QByteArray serializeRequest(const ParsedRequest& r) {
    QJsonObject obj{{QStringLiteral("apiVersion"), r.apiVersion}, {QStringLiteral("id"), r.id}, {QStringLiteral("method"), r.method}};
    if (r.workspace) obj.insert(QStringLiteral("workspace"), *r.workspace);
    if (!r.params.isEmpty()) obj.insert(QStringLiteral("params"), r.params);
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

std::optional<ResponseEnvelope> parseResponse(const QByteArray& frame) {
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(frame, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) return std::nullopt;
    const auto obj = doc.object();
    if (!obj.value(QStringLiteral("ok")).isBool() || !obj.value(QStringLiteral("apiVersion")).isDouble()) return std::nullopt;
    ResponseEnvelope r;
    r.apiVersion = obj.value(QStringLiteral("apiVersion")).toInt();
    r.id = obj.value(QStringLiteral("id"));
    r.ok = obj.value(QStringLiteral("ok")).toBool();
    if (obj.value(QStringLiteral("workspace")).isString()) r.workspace = obj.value(QStringLiteral("workspace")).toString();
    if (r.ok) {
        if (!obj.value(QStringLiteral("result")).isObject()) return std::nullopt;
        r.result = obj.value(QStringLiteral("result")).toObject();
        return r;
    }
    const auto error = obj.value(QStringLiteral("error"));
    if (!error.isObject()) return std::nullopt;
    const auto e = error.toObject();
    if (!e.value(QStringLiteral("code")).isString() || !e.value(QStringLiteral("message")).isString()) return std::nullopt;
    const auto code = parseCode(e.value(QStringLiteral("code")).toString());
    r.error.code = code.value_or(ErrorCode::InternalError);
    r.error.message = e.value(QStringLiteral("message")).toString();
    r.error.details = e.value(QStringLiteral("details")).toObject();
    if (!code) r.error.details.insert(QStringLiteral("unknownCode"), e.value(QStringLiteral("code")));
    return r;
}

QByteArray serializeResponse(const ResponseEnvelope& r, bool pretty) {
    struct Field { QString key; QJsonValue value; };
    QList<Field> fields{{QStringLiteral("apiVersion"), r.apiVersion}, {QStringLiteral("id"), r.id}, {QStringLiteral("ok"), r.ok}};
    if (r.workspace) fields.append({QStringLiteral("workspace"), *r.workspace});
    if (r.ok) {
        fields.append({QStringLiteral("result"), r.result});
    } else {
        fields.append({QStringLiteral("error"), QJsonValue(errorToJson(r.error))});
    }

    QString out;
    if (!pretty) {
        QStringList parts;
        for (const auto& f : fields) {
            if (f.key == QLatin1String("error")) {
                // Documented member order: code, message, details.
                const auto& e = r.error;
                parts << QStringLiteral("\"error\":{\"code\":%1,\"message\":%2,\"details\":%3}")
                             .arg(compactValue(codeString(e.code)), compactValue(e.message), compactValue(e.details));
            } else {
                parts << compactValue(f.key) + QLatin1Char(':') + compactValue(f.value);
            }
        }
        out = QLatin1Char('{') + parts.join(QLatin1Char(',')) + QLatin1Char('}');
    } else {
        QStringList parts;
        for (const auto& f : fields) {
            parts << QStringLiteral("  ") + compactValue(f.key) + QStringLiteral(": ") + indentContinuation(prettyValue(f.value), QStringLiteral("  "));
        }
        out = QStringLiteral("{\n") + parts.join(QStringLiteral(",\n")) + QStringLiteral("\n}");
    }
    return out.toUtf8();
}

} // namespace zinc::application
