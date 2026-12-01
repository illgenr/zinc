#include "application/Schema.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace zinc::application {

namespace {

using Violation = std::optional<SchemaViolation>;

Violation bad(const QString& path, const QString& keyword, const QString& message) {
    return SchemaViolation{path, keyword, message};
}

bool isIntegral(const QJsonValue& v) {
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    return d == static_cast<double>(static_cast<qint64>(d));
}

bool matchesType(const QJsonValue& v, const QString& type) {
    if (type == QLatin1String("string")) return v.isString();
    if (type == QLatin1String("boolean")) return v.isBool();
    if (type == QLatin1String("null")) return v.isNull();
    if (type == QLatin1String("object")) return v.isObject();
    if (type == QLatin1String("array")) return v.isArray();
    if (type == QLatin1String("number")) return v.isDouble();
    if (type == QLatin1String("integer")) return isIntegral(v);
    return false;
}

QString typeName(const QJsonValue& v) {
    if (v.isString()) return QStringLiteral("string");
    if (v.isBool()) return QStringLiteral("boolean");
    if (v.isNull()) return QStringLiteral("null");
    if (v.isObject()) return QStringLiteral("object");
    if (v.isArray()) return QStringLiteral("array");
    if (v.isDouble()) return QStringLiteral("number");
    return QStringLiteral("undefined");
}

QJsonObject resolveRef(const QJsonObject& schema, const QJsonObject& root) {
    const auto ref = schema.value(QStringLiteral("$ref")).toString();
    static const QString prefix = QStringLiteral("#/$defs/");
    if (!ref.startsWith(prefix)) return schema;
    return root.value(QStringLiteral("$defs")).toObject().value(ref.mid(prefix.size())).toObject();
}

Violation check(const QJsonValue& value, const QJsonObject& rawSchema, const QJsonObject& root, const QString& path);

Violation checkObject(const QJsonObject& obj, const QJsonObject& schema, const QJsonObject& root, const QString& path) {
    const auto properties = schema.value(QStringLiteral("properties")).toObject();
    for (const auto& req : schema.value(QStringLiteral("required")).toArray()) {
        if (!obj.contains(req.toString())) {
            return bad(path + QLatin1Char('.') + req.toString(), QStringLiteral("required"),
                       QStringLiteral("Missing required field '%1'").arg(req.toString()));
        }
    }
    const bool closed = schema.contains(QStringLiteral("additionalProperties"))
        && schema.value(QStringLiteral("additionalProperties")).isBool()
        && !schema.value(QStringLiteral("additionalProperties")).toBool();
    // Deterministic order: schema property order is alphabetical in QJsonObject; iterate the input.
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        const auto childPath = path + QLatin1Char('.') + it.key();
        if (!properties.contains(it.key())) {
            if (closed) return bad(childPath, QStringLiteral("additionalProperties"), QStringLiteral("Unknown field '%1'").arg(it.key()));
            continue;
        }
        if (auto v = check(it.value(), properties.value(it.key()).toObject(), root, childPath)) return v;
    }
    return std::nullopt;
}

Violation check(const QJsonValue& value, const QJsonObject& rawSchema, const QJsonObject& root, const QString& path) {
    const auto schema = resolveRef(rawSchema, root);

    if (schema.contains(QStringLiteral("const")) && value != schema.value(QStringLiteral("const"))) {
        return bad(path, QStringLiteral("const"), QStringLiteral("Value is not the allowed constant"));
    }
    if (schema.contains(QStringLiteral("enum"))) {
        bool found = false;
        for (const auto& candidate : schema.value(QStringLiteral("enum")).toArray()) {
            if (candidate == value) found = true;
        }
        if (!found) return bad(path, QStringLiteral("enum"), QStringLiteral("Value is not one of the allowed values"));
    }
    if (schema.contains(QStringLiteral("type"))) {
        const auto t = schema.value(QStringLiteral("type"));
        bool ok = false;
        if (t.isString()) {
            ok = matchesType(value, t.toString());
        } else {
            for (const auto& alt : t.toArray()) ok = ok || matchesType(value, alt.toString());
        }
        if (!ok) return bad(path, QStringLiteral("type"), QStringLiteral("Expected %1 but got %2")
                                .arg(t.isString() ? t.toString() : QStringLiteral("a different type"), typeName(value)));
    }
    if (schema.contains(QStringLiteral("oneOf"))) {
        int matches = 0;
        for (const auto& alt : schema.value(QStringLiteral("oneOf")).toArray()) {
            if (!check(value, alt.toObject(), root, path)) ++matches;
        }
        if (matches != 1) return bad(path, QStringLiteral("oneOf"), QStringLiteral("Value must match exactly one alternative"));
    }
    if (value.isString()) {
        const auto bytes = value.toString().toUtf8().size();
        if (schema.contains(QStringLiteral("minLength")) && bytes < schema.value(QStringLiteral("minLength")).toInt()) {
            return bad(path, QStringLiteral("minLength"), QStringLiteral("String is shorter than %1").arg(schema.value(QStringLiteral("minLength")).toInt()));
        }
        if (schema.contains(QStringLiteral("maxLength")) && bytes > schema.value(QStringLiteral("maxLength")).toInt()) {
            return bad(path, QStringLiteral("maxLength"), QStringLiteral("String is longer than %1 bytes").arg(schema.value(QStringLiteral("maxLength")).toInt()));
        }
        if (schema.contains(QStringLiteral("pattern"))) {
            const QRegularExpression re(schema.value(QStringLiteral("pattern")).toString());
            if (!re.match(value.toString()).hasMatch()) return bad(path, QStringLiteral("pattern"), QStringLiteral("String does not match the required pattern"));
        }
    }
    if (value.isDouble()) {
        if (schema.contains(QStringLiteral("minimum")) && value.toDouble() < schema.value(QStringLiteral("minimum")).toDouble()) {
            return bad(path, QStringLiteral("minimum"), QStringLiteral("Number is below the minimum"));
        }
        if (schema.contains(QStringLiteral("maximum")) && value.toDouble() > schema.value(QStringLiteral("maximum")).toDouble()) {
            return bad(path, QStringLiteral("maximum"), QStringLiteral("Number is above the maximum"));
        }
    }
    if (value.isArray()) {
        const auto arr = value.toArray();
        if (schema.contains(QStringLiteral("minItems")) && arr.size() < schema.value(QStringLiteral("minItems")).toInt()) {
            return bad(path, QStringLiteral("minItems"), QStringLiteral("Array has too few items"));
        }
        if (schema.contains(QStringLiteral("maxItems")) && arr.size() > schema.value(QStringLiteral("maxItems")).toInt()) {
            return bad(path, QStringLiteral("maxItems"), QStringLiteral("Array has too many items"));
        }
        if (schema.contains(QStringLiteral("items"))) {
            const auto itemSchema = schema.value(QStringLiteral("items")).toObject();
            for (int i = 0; i < arr.size(); ++i) {
                if (auto v = check(arr.at(i), itemSchema, root, path + QStringLiteral("[%1]").arg(i))) return v;
            }
        }
    }
    if (value.isObject()) return checkObject(value.toObject(), schema, root, path);
    return std::nullopt;
}

} // namespace

std::optional<SchemaViolation> validateAgainstSchema(const QJsonValue& value, const QJsonObject& schema, const QString& path) {
    return check(value, schema, schema, path);
}

QJsonObject parseSchema(const char* json) {
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(QByteArray(json), &error);
    return error.error == QJsonParseError::NoError ? doc.object() : QJsonObject{};
}

} // namespace zinc::application
