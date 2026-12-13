#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include "daemon/AutoExportRule.hpp"
#include "ui/controllers/SyncServicePolicy.hpp"

namespace zinc::daemon {

inline constexpr int kExitOk = 0;
inline constexpr int kExitConfigError = 2;
inline constexpr int kExitStartupError = 3;
inline constexpr int kExitRuntimeError = 4;

/**
 * DaemonConfig - Parsed configuration for the headless `zincd` service.
 */
struct DaemonConfig {
    QString workspace;
    QString stateDir;
    QString runtimeDir;
    int shutdownTimeoutMs = 15000;
    QString logLevel = QStringLiteral("info"); // debug | info | warning | error
    zinc::ui::SyncPolicyConfig sync;
    QList<AutoExportRule> autoExports;
    QString configFile;
    QString initWorkspacePath;
    bool usedDefaultWorkspace = false;
    bool showHelp = false;
    bool showVersion = false;
};

struct DaemonConfigParseResult {
    bool ok = false;
    int exitCode = kExitConfigError;
    DaemonConfig config;
    QString error;
};

// `arguments` excludes the program name.
[[nodiscard]] DaemonConfigParseResult parseDaemonConfig(const QStringList& arguments);

// Resolves the default workspace directory from XDG_DATA_HOME or HOME.
// Returns an empty string and populates `error` if neither is set to an absolute path.
[[nodiscard]] QString resolveDefaultWorkspacePath(QString* error = nullptr);

// Resolves the runtime socket directory. An empty `overrideBase` uses `endpoint::runtimeDirectory()`,
// while a non-empty override appends `zinc-api` just like `ZINC_API_RUNTIME_DIR`.
[[nodiscard]] QString resolveRuntimeDirectory(const QString& overrideBase);

[[nodiscard]] QString daemonUsageText();

} // namespace zinc::daemon
