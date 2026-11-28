#include "extensions/ExtensionManifest.hpp"

#include "extensions/ExtensionProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

namespace zinc::extensions {

namespace {

const QRegularExpression kPackageIdPattern(
    QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*(?:\\.[a-z0-9]+(?:-[a-z0-9]+)*)+$"));
const QRegularExpression kCommandIdPattern(QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*$"));
const QRegularExpression kVersionPattern(
    QStringLiteral("^(0|[1-9][0-9]{0,8})\\.(0|[1-9][0-9]{0,8})\\.(0|[1-9][0-9]{0,8})$"));
const QRegularExpression kEntryPattern(QStringLiteral("^[A-Za-z0-9_-]{1,64}\\.scm$"));

constexpr qsizetype kMaxIdLength = 128;
constexpr qsizetype kMaxCommandIdLength = 64;
constexpr qsizetype kMaxTitleLength = 80;
constexpr qsizetype kMaxDescriptionLength = 500;

class Checker {
public:
    void issue(const QString& code, const QString& path, const QString& message) {
        issues.append(ManifestIssue{code, path, message});
    }

    void unknownKeys(const QJsonObject& object, const QSet<QString>& allowed, const QString& path) {
        for (const QString& key : object.keys()) {
            if (!allowed.contains(key)) {
                issue(QStringLiteral("unknown-field"), path + QStringLiteral(".") + key,
                      QStringLiteral("unknown field"));
            }
        }
    }

    QString text(const QJsonObject& object, const QString& key, const QString& path,
                 qsizetype maxLength, bool required = true) {
        const QJsonValue value = object.value(key);
        const QString at = path + QStringLiteral(".") + key;
        if (value.isUndefined() && !required) {
            return {};
        }
        if (!value.isString()) {
            issue(value.isUndefined() ? QStringLiteral("missing-field")
                                      : QStringLiteral("wrong-type"),
                  at, QStringLiteral("expected a string"));
            return {};
        }
        const QString s = value.toString();
        if (s.trimmed().isEmpty() && required) {
            issue(QStringLiteral("empty-field"), at, QStringLiteral("must not be empty"));
        } else if (s.size() > maxLength) {
            issue(QStringLiteral("too-long"), at,
                  QStringLiteral("must be at most %1 characters").arg(maxLength));
        }
        return s;
    }

    void matches(const QString& value, const QRegularExpression& pattern, const QString& code,
                 const QString& path, const QString& message) {
        if (!value.isEmpty() && !pattern.match(value).hasMatch()) {
            issue(code, path, message);
        }
    }

    ManifestIssues issues;
};

QStringList parseCapabilities(Checker& c, const QJsonValue& value, const QString& path) {
    if (!value.isArray()) {
        c.issue(value.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                path, QStringLiteral("expected an array of capability names"));
        return {};
    }
    const QStringList known = knownCapabilities();
    QStringList out;
    const QJsonArray array = value.toArray();
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString at = QStringLiteral("%1[%2]").arg(path).arg(i);
        if (!array.at(i).isString()) {
            c.issue(QStringLiteral("wrong-type"), at, QStringLiteral("expected a string"));
            continue;
        }
        const QString cap = array.at(i).toString();
        if (!known.contains(cap)) {
            c.issue(QStringLiteral("unknown-capability"), at,
                    QStringLiteral("unknown capability \"%1\"").arg(cap));
        } else if (out.contains(cap)) {
            c.issue(QStringLiteral("duplicate-capability"), at,
                    QStringLiteral("capability listed twice"));
        } else {
            out.append(cap);
        }
    }
    return out;
}

QList<ManifestCommand> parseCommands(Checker& c, const QJsonValue& value) {
    const QString path = QStringLiteral("$.commands");
    if (!value.isArray()) {
        c.issue(value.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                path, QStringLiteral("expected an array of commands"));
        return {};
    }
    const QJsonArray array = value.toArray();
    if (array.isEmpty() || array.size() > kMaxCommandsPerPackage) {
        c.issue(QStringLiteral("command-count"), path,
                QStringLiteral("must declare between 1 and %1 commands").arg(kMaxCommandsPerPackage));
    }
    QList<ManifestCommand> out;
    QSet<QString> seen;
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString at = QStringLiteral("%1[%2]").arg(path).arg(i);
        if (!array.at(i).isObject()) {
            c.issue(QStringLiteral("wrong-type"), at, QStringLiteral("expected an object"));
            continue;
        }
        const QJsonObject object = array.at(i).toObject();
        c.unknownKeys(object, {QStringLiteral("id"), QStringLiteral("title"),
                               QStringLiteral("capabilities")},
                      at);
        ManifestCommand command;
        command.id = c.text(object, QStringLiteral("id"), at, kMaxCommandIdLength);
        c.matches(command.id, kCommandIdPattern, QStringLiteral("invalid-command-id"),
                  at + QStringLiteral(".id"),
                  QStringLiteral("use lowercase letters, digits and single hyphens"));
        if (!command.id.isEmpty() && seen.contains(command.id)) {
            c.issue(QStringLiteral("duplicate-command-id"), at + QStringLiteral(".id"),
                    QStringLiteral("command ID used twice"));
        }
        seen.insert(command.id);
        command.title = c.text(object, QStringLiteral("title"), at, kMaxTitleLength);
        command.capabilities = parseCapabilities(c, object.value(QStringLiteral("capabilities")),
                                                 at + QStringLiteral(".capabilities"));
        out.append(command);
    }
    return out;
}

}  // namespace

QStringList knownCapabilities() {
    return {kCapSelectionRead, kCapSelectionReplace};
}

QString qualifiedCommandId(const QString& packageId, const QString& commandId) {
    return packageId + QLatin1Char('/') + commandId;
}

static SchemeRuntimeKind parseRuntime(Checker& c, const QJsonValue& value) {
    if (value.isUndefined()) {
        return SchemeRuntimeKind::Biwa;
    }
    const auto kind = value.isString() ? parseSchemeRuntimeId(value.toString()) : std::nullopt;
    if (!kind) {
        c.issue(QStringLiteral("unsupported-runtime"), QStringLiteral("$.runtime"),
                QStringLiteral("expected \"biwa\" or \"gambit\""));
        return SchemeRuntimeKind::Biwa;
    }
    return *kind;
}

Result<Manifest, ManifestIssues> parseManifest(const QByteArray& json) {
    using R = Result<Manifest, ManifestIssues>;
    const auto single = [](const QString& code, const QString& message) {
        return R::err(ManifestIssues{ManifestIssue{code, QStringLiteral("$"), message}});
    };
    if (json.size() > kMaxManifestBytes) {
        return single(QStringLiteral("too-large"), QStringLiteral("manifest.json is too large"));
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return single(QStringLiteral("invalid-json"),
                      QStringLiteral("invalid JSON at offset %1: %2")
                          .arg(parseError.offset)
                          .arg(parseError.errorString()));
    }
    if (!doc.isObject()) {
        return single(QStringLiteral("wrong-type"), QStringLiteral("expected a JSON object"));
    }

    const QJsonObject root = doc.object();
    const QString at = QStringLiteral("$");
    Checker c;
    c.unknownKeys(root, {QStringLiteral("id"), QStringLiteral("version"),
                         QStringLiteral("apiVersion"), QStringLiteral("name"),
                         QStringLiteral("description"), QStringLiteral("entry"),
                         QStringLiteral("commands"), QStringLiteral("runtime")},
                  at);

    Manifest manifest;
    const QJsonValue api = root.value(QStringLiteral("apiVersion"));
    if (!api.isDouble() || api.toDouble() != api.toInt()) {
        c.issue(api.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                QStringLiteral("$.apiVersion"), QStringLiteral("expected an integer"));
    } else if (api.toInt() != kApiVersion) {
        // Stop here: other fields are interpreted by the API version.
        return single(QStringLiteral("unsupported-api"),
                      QStringLiteral("apiVersion %1 is not supported (this Zinc supports %2)")
                          .arg(api.toInt())
                          .arg(kApiVersion));
    }
    manifest.apiVersion = api.toInt();

    manifest.id = c.text(root, QStringLiteral("id"), at, kMaxIdLength);
    c.matches(manifest.id, kPackageIdPattern, QStringLiteral("invalid-id"), QStringLiteral("$.id"),
              QStringLiteral("use a lowercase reverse-domain ID such as org.example.tools"));
    manifest.version = c.text(root, QStringLiteral("version"), at, 32);
    c.matches(manifest.version, kVersionPattern, QStringLiteral("invalid-version"),
              QStringLiteral("$.version"), QStringLiteral("use MAJOR.MINOR.PATCH"));
    manifest.name = c.text(root, QStringLiteral("name"), at, kMaxTitleLength);
    manifest.description =
        c.text(root, QStringLiteral("description"), at, kMaxDescriptionLength, false);
    manifest.entry = c.text(root, QStringLiteral("entry"), at, 64);
    c.matches(manifest.entry, kEntryPattern, QStringLiteral("invalid-entry"),
              QStringLiteral("$.entry"), QStringLiteral("must name a .scm file in the package folder"));
    manifest.runtime = parseRuntime(c, root.value(QStringLiteral("runtime")));
    manifest.commands = parseCommands(c, root.value(QStringLiteral("commands")));

    if (!c.issues.isEmpty()) {
        return R::err(c.issues);
    }
    return R::ok(manifest);
}

}  // namespace zinc::extensions
