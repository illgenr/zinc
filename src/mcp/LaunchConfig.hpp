#pragma once

#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace zinc::mcp {

struct LaunchOptions {
    std::optional<QString> zincPath;
    std::optional<QString> dbPath;
    std::optional<QString> workspaceToken;
    bool readOnly = false;
    bool showHelp = false;
    bool showVersion = false;
};

struct ResolvedLaunchConfig {
    QString zincExecutable;
    std::optional<QString> dbPath;
    std::optional<QString> workspaceToken;
    bool readOnly = false;
    int backendTimeoutMs = 40000;
    int shutdownGraceMs = 1000;
};

struct ParseLaunchResult {
    std::optional<LaunchOptions> options;
    QString error;
};

struct ResolveLaunchResult {
    std::optional<ResolvedLaunchConfig> config;
    QString error;
};

struct PathCheck {
    bool exists = false;
    bool isDir = false;
    bool isExecutable = false;
};

using PathCheckFn = std::function<PathCheck(const QString& path)>;

[[nodiscard]] QString usageText();
[[nodiscard]] ParseLaunchResult parseLaunchArguments(const QStringList& args);

[[nodiscard]] PathCheck defaultPathCheck(const QString& path);

[[nodiscard]] ResolveLaunchResult resolveLaunchConfig(
    const LaunchOptions& opts,
    const QString& bridgeExecutablePath,
    const QString& workingDir,
    bool isMacOs,
    bool isWindows,
    const PathCheckFn& checkPath = defaultPathCheck);

[[nodiscard]] ResolveLaunchResult resolveLaunchConfig(
    const LaunchOptions& opts,
    const QString& bridgeExecutablePath,
    const QString& workingDir);

} // namespace zinc::mcp
