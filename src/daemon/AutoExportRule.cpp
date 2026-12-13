#include "daemon/AutoExportRule.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <cmath>

namespace zinc::daemon {
namespace {

void setError(QString* out, const QString& message) {
    if (out) {
        *out = message;
    }
}

QString cleanAbsolute(const QString& path) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    return QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

bool isSameOrChildPath(const QString& candidate, const QString& base) {
    const QString cleanCandidate = QDir::cleanPath(candidate);
    const QString cleanBase = QDir::cleanPath(base);
    if (cleanCandidate.isEmpty() || cleanBase.isEmpty()) {
        return false;
    }
    if (cleanCandidate == cleanBase) {
        return true;
    }
    const QString prefix = cleanBase.endsWith(QLatin1Char('/'))
        ? cleanBase
        : (cleanBase + QLatin1Char('/'));
    return cleanCandidate.startsWith(prefix);
}

bool isSafeFileNameComponent(const QString& component) {
    if (component.isEmpty() || component == QLatin1String(".") || component == QLatin1String("..")) {
        return false;
    }
    for (const QChar ch : component) {
        if (ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char('\0')) {
            return false;
        }
    }
    return true;
}

bool readStrictJsonInt(const QJsonValue& value, int* out) {
    if (!value.isDouble()) {
        return false;
    }
    const double raw = value.toDouble();
    if (!std::isfinite(raw) || std::floor(raw) != raw) {
        return false;
    }
    if (raw < 0 || raw > kMaxAutoExportDebounceMs) {
        return false;
    }
    *out = static_cast<int>(raw);
    return true;
}

} // namespace

bool isValidExportRuleId(const QString& id) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
    return re.match(id).hasMatch();
}

QString normalizeExportFormat(const QString& format) {
    const QString normalized = format.trimmed().toLower();
    if (normalized == QLatin1String("html") || normalized == QLatin1String("htm")) {
        return QStringLiteral("html");
    }
    if (normalized == QLatin1String("markdown") || normalized == QLatin1String("md")) {
        return QStringLiteral("markdown");
    }
    return {};
}

QString autoExportSourceName(AutoExportSource source) {
    switch (source) {
    case AutoExportSource::Config:
        return QStringLiteral("config");
    case AutoExportSource::Dynamic:
        return QStringLiteral("dynamic");
    }
    return QStringLiteral("config");
}

QString normalizeExportDirectory(const QString& path) {
    return cleanAbsolute(path);
}

bool validateAutoExportRule(const AutoExportRule& rule, QString* error) {
    if (!isValidExportRuleId(rule.id)) {
        setError(error,
                 QStringLiteral("Invalid export rule id '%1' (must match ^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$)")
                     .arg(rule.id));
        return false;
    }
    if (rule.notebook.trimmed().isEmpty()) {
        setError(error, QStringLiteral("Export rule '%1' requires a non-empty 'notebook'").arg(rule.id));
        return false;
    }
    if (rule.directory.trimmed().isEmpty()) {
        setError(error, QStringLiteral("Export rule '%1' requires a non-empty 'directory'").arg(rule.id));
        return false;
    }
    if (normalizeExportFormat(rule.format).isEmpty()) {
        setError(error,
                 QStringLiteral("Export rule '%1' has invalid format '%2' (expected html or markdown)")
                     .arg(rule.id, rule.format));
        return false;
    }
    if (rule.debounceMs < 0 || rule.debounceMs > kMaxAutoExportDebounceMs) {
        setError(error,
                 QStringLiteral("Export rule '%1' debounceMs must be between 0 and %2 (got %3)")
                     .arg(rule.id)
                     .arg(kMaxAutoExportDebounceMs)
                     .arg(rule.debounceMs));
        return false;
    }
    return true;
}

bool validateAutoExportDirectorySafety(const QString& cleanDir,
                                       const QString& canonicalWorkspace,
                                       const QString& stateDir,
                                       const QString& runtimeDir,
                                       QString* error) {
    const QString target = cleanAbsolute(cleanDir);
    if (target.isEmpty()) {
        setError(error, QStringLiteral("Export directory cannot be empty"));
        return false;
    }

    const QString ws = cleanAbsolute(canonicalWorkspace);
    if (!ws.isEmpty()) {
        if (target == ws) {
            setError(error, QStringLiteral("Export directory cannot be the workspace root: %1").arg(target));
            return false;
        }
        const QString zincInternal = QDir(ws).filePath(QStringLiteral(".zinc"));
        if (isSameOrChildPath(target, zincInternal)) {
            setError(error,
                     QStringLiteral("Export directory cannot be inside the workspace .zinc directory: %1")
                         .arg(target));
            return false;
        }
    }

    const QString state = cleanAbsolute(stateDir);
    if (!state.isEmpty() && isSameOrChildPath(target, state)) {
        setError(error, QStringLiteral("Export directory cannot be inside daemon stateDir: %1").arg(target));
        return false;
    }

    const QString runtime = cleanAbsolute(runtimeDir);
    if (!runtime.isEmpty() && isSameOrChildPath(target, runtime)) {
        setError(error, QStringLiteral("Export directory cannot be inside daemon runtimeDir: %1").arg(target));
        return false;
    }

    return true;
}

bool validateRuleDirectoryUniqueness(const QList<AutoExportRule>& rules, QString* error) {
    QSet<QString> seen;
    for (const auto& rule : rules) {
        const QString dir = cleanAbsolute(rule.directory);
        if (dir.isEmpty()) {
            continue;
        }
        if (seen.contains(dir)) {
            setError(error,
                     QStringLiteral("Duplicate export directory '%1' (rule '%2')")
                         .arg(dir, rule.id));
            return false;
        }
        seen.insert(dir);
    }
    return true;
}

bool isSafeRelativeManagedPath(const QString& relPath) {
    if (relPath.isEmpty()) {
        return false;
    }
    if (relPath.startsWith(QLatin1String("attachments/"))) {
        const QString leaf = relPath.mid(12);
        return isSafeFileNameComponent(leaf);
    }
    return isSafeFileNameComponent(relPath);
}

QStringList computeStaleManagedFiles(const QStringList& previousManaged,
                                     const QStringList& currentManaged) {
    QSet<QString> currentSet;
    currentSet.reserve(currentManaged.size());
    for (const auto& path : currentManaged) {
        currentSet.insert(path);
    }

    QSet<QString> staleSet;
    for (const auto& path : previousManaged) {
        if (!currentSet.contains(path) && isSafeRelativeManagedPath(path)) {
            staleSet.insert(path);
        }
    }

    QStringList stale = staleSet.values();
    stale.sort();
    return stale;
}

QJsonObject ruleToJson(const AutoExportRule& rule) {
    return QJsonObject{
        {QStringLiteral("id"), rule.id},
        {QStringLiteral("notebook"), rule.notebook},
        {QStringLiteral("directory"), rule.directory},
        {QStringLiteral("format"), normalizeExportFormat(rule.format)},
        {QStringLiteral("includeAttachments"), rule.includeAttachments},
        {QStringLiteral("debounceMs"), rule.debounceMs},
        {QStringLiteral("exportOnStart"), rule.exportOnStart},
        {QStringLiteral("enabled"), rule.enabled},
        {QStringLiteral("source"), autoExportSourceName(rule.source)},
    };
}

std::optional<AutoExportRule> ruleFromJson(const QJsonObject& obj,
                                           AutoExportSource source,
                                           QString* error) {
    AutoExportRule rule;
    rule.id = obj.value(QStringLiteral("id")).toString().trimmed();
    rule.notebook = obj.value(QStringLiteral("notebook")).toString().trimmed();
    rule.directory = normalizeExportDirectory(obj.value(QStringLiteral("directory")).toString());
    rule.source = source;

    if (obj.contains(QStringLiteral("format"))) {
        if (!obj.value(QStringLiteral("format")).isString()) {
            setError(error, QStringLiteral("Export rule '%1': 'format' must be a string").arg(rule.id));
            return std::nullopt;
        }
        const QString rawFmt = obj.value(QStringLiteral("format")).toString();
        const QString fmt = normalizeExportFormat(rawFmt);
        if (fmt.isEmpty()) {
            setError(error,
                     QStringLiteral("Export rule '%1': invalid format '%2' (expected html or markdown)")
                         .arg(rule.id, rawFmt));
            return std::nullopt;
        }
        rule.format = fmt;
    }

    if (obj.contains(QStringLiteral("includeAttachments"))) {
        if (!obj.value(QStringLiteral("includeAttachments")).isBool()) {
            setError(error,
                     QStringLiteral("Export rule '%1': 'includeAttachments' must be a boolean").arg(rule.id));
            return std::nullopt;
        }
        rule.includeAttachments = obj.value(QStringLiteral("includeAttachments")).toBool();
    }

    if (obj.contains(QStringLiteral("debounceMs"))) {
        int ms = kDefaultAutoExportDebounceMs;
        if (!readStrictJsonInt(obj.value(QStringLiteral("debounceMs")), &ms)) {
            setError(error,
                     QStringLiteral("Export rule '%1': 'debounceMs' must be an integer between 0 and %2")
                         .arg(rule.id)
                         .arg(kMaxAutoExportDebounceMs));
            return std::nullopt;
        }
        rule.debounceMs = ms;
    }

    if (obj.contains(QStringLiteral("exportOnStart"))) {
        if (!obj.value(QStringLiteral("exportOnStart")).isBool()) {
            setError(error,
                     QStringLiteral("Export rule '%1': 'exportOnStart' must be a boolean").arg(rule.id));
            return std::nullopt;
        }
        rule.exportOnStart = obj.value(QStringLiteral("exportOnStart")).toBool();
    }

    if (obj.contains(QStringLiteral("enabled"))) {
        if (!obj.value(QStringLiteral("enabled")).isBool()) {
            setError(error,
                     QStringLiteral("Export rule '%1': 'enabled' must be a boolean").arg(rule.id));
            return std::nullopt;
        }
        rule.enabled = obj.value(QStringLiteral("enabled")).toBool();
    }

    if (!validateAutoExportRule(rule, error)) {
        return std::nullopt;
    }
    return rule;
}

} // namespace zinc::daemon
