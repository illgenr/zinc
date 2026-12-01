#pragma once

// Validator for the restricted JSON Schema subset used by operation descriptors
// (docs/application-api.md section 7): type, properties, required, additionalProperties:false,
// items, enum, const, oneOf, minLength, maxLength, minimum, maximum, minItems, maxItems, pattern,
// $defs/$ref. String lengths are measured in UTF-8 bytes (section 7: a byte-oriented bound).
// Pure: Qt Core only.

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <optional>

namespace zinc::application {

struct SchemaViolation {
    QString path;     // e.g. "params.blocks[0].type"
    QString keyword;  // the schema keyword that failed, e.g. "maxLength", "additionalProperties"
    QString message;  // English description
};

// Validates `value` against `schema`; `$ref` ("#/$defs/Name") resolves against `schema` itself.
// Returns the first violation, or nullopt when the value conforms. `path` names the value.
[[nodiscard]] std::optional<SchemaViolation> validateAgainstSchema(const QJsonValue& value,
                                                                   const QJsonObject& schema,
                                                                   const QString& path = QStringLiteral("params"));

// Parses a schema written as JSON text (used for descriptors); returns an empty object on a syntax error.
[[nodiscard]] QJsonObject parseSchema(const char* json);

} // namespace zinc::application
