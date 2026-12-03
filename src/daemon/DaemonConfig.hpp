#pragma once

#include <QString>
#include <QStringList>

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
    QString configFile;
    QString initWorkspacePath;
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

// Resolves the runtime socket directory. An empty `overrideBase` uses `endpoint::runtimeDirectory()`,
// while a non-empty override appends `zinc-api` just like `ZINC_API_RUNTIME_DIR`.
[[nodiscard]] QString resolveRuntimeDirectory(const QString& overrideBase);

[[nodiscard]] QString daemonUsageText();

} // namespace zinc::daemon
