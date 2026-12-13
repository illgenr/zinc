#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace zinc::daemon {

inline constexpr int kDefaultAutoExportDebounceMs = 250;
inline constexpr int kMaxAutoExportDebounceMs = 3600000;

enum class AutoExportSource {
    Config,
    Dynamic,
};

struct AutoExportRule {
    QString id;
    QString notebook;                        // notebookId or exact notebook name
    QString directory;                       // clean absolute path
    QString format = QStringLiteral("html"); // "html" | "markdown"
    bool includeAttachments = false;
    int debounceMs = kDefaultAutoExportDebounceMs;
    bool exportOnStart = true;
    bool enabled = true;
    AutoExportSource source = AutoExportSource::Config;
};

[[nodiscard]] bool isValidExportRuleId(const QString& id);
[[nodiscard]] QString normalizeExportFormat(const QString& format);
[[nodiscard]] QString autoExportSourceName(AutoExportSource source);
[[nodiscard]] QString normalizeExportDirectory(const QString& path);

[[nodiscard]] bool validateAutoExportRule(const AutoExportRule& rule, QString* error = nullptr);
[[nodiscard]] bool validateAutoExportDirectorySafety(const QString& cleanDir,
                                                     const QString& canonicalWorkspace,
                                                     const QString& stateDir,
                                                     const QString& runtimeDir,
                                                     QString* error = nullptr);
[[nodiscard]] bool validateRuleDirectoryUniqueness(const QList<AutoExportRule>& rules,
                                                   QString* error = nullptr);

[[nodiscard]] bool isSafeRelativeManagedPath(const QString& relPath);
[[nodiscard]] QStringList computeStaleManagedFiles(const QStringList& previousManaged,
                                                   const QStringList& currentManaged);

[[nodiscard]] QJsonObject ruleToJson(const AutoExportRule& rule);
[[nodiscard]] std::optional<AutoExportRule> ruleFromJson(const QJsonObject& obj,
                                                         AutoExportSource source,
                                                         QString* error = nullptr);

} // namespace zinc::daemon
