#include "mcp/LaunchConfig.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStringList>

#include <algorithm>

namespace zinc::mcp {

namespace {

constexpr int kMaxWorkspaceTokenBytes = 128;
constexpr int kDefaultBackendTimeoutMs = 40000;
constexpr int kMinBackendTimeoutMs = 50;
constexpr int kMaxBackendTimeoutMs = 600000;
constexpr int kDefaultShutdownGraceMs = 1000;
constexpr int kMinShutdownGraceMs = 20;
constexpr int kMaxShutdownGraceMs = 30000;

int readBoundedEnvInt(const char* name, int fallback, int minVal, int maxVal) {
    if (!qEnvironmentVariableIsSet(name)) {
        return fallback;
    }
    bool ok = false;
    const int parsed = qEnvironmentVariable(name).trimmed().toInt(&ok);
    if (!ok) {
        return fallback;
    }
    return std::clamp(parsed, minVal, maxVal);
}

bool hasControlCharacters(const QString& text) {
    for (const QChar ch : text) {
        const ushort code = ch.unicode();
        if (code < 0x20 || code == 0x7F) {
            return true;
        }
    }
    return false;
}

QString resolvePath(const QString& path, const QString& workingDir) {
    const QDir base(workingDir.isEmpty() ? QDir::currentPath() : workingDir);
    return QDir::cleanPath(base.absoluteFilePath(path));
}

QStringList candidateZincPaths(const QString& bridgeExecutablePath, bool isMacOs, bool isWindows) {
    const QFileInfo bridgeInfo(bridgeExecutablePath);
    const QString bridgeDir = bridgeInfo.absolutePath();
    const QString exeName = isWindows ? QStringLiteral("zinc.exe") : QStringLiteral("zinc");

    QStringList candidates;
    candidates << QDir::cleanPath(bridgeDir + QLatin1Char('/') + exeName);
    if (isMacOs) {
        candidates << QDir::cleanPath(bridgeDir + QStringLiteral("/zinc.app/Contents/MacOS/zinc"));
        candidates << QDir::cleanPath(bridgeDir + QStringLiteral("/../zinc.app/Contents/MacOS/zinc"));
    }
    return candidates;
}

} // namespace

QString usageText() {
    return QStringLiteral(
        "Usage: zinc-mcp [options]\n"
        "\n"
        "Model Context Protocol (MCP) stdio server for Zinc Notes.\n"
        "\n"
        "Options:\n"
        "  --zinc <path>         Explicit path to the zinc executable\n"
        "  --db <path>           Compatibility SQLite database path\n"
        "  --workspace <token>   Pin to an explicit Zinc workspace token\n"
        "  --read-only           Disable write tools and run in read-only mode\n"
        "  -h, --help            Show this help message and exit\n"
        "  -v, --version         Show version and exit\n");
}

ParseLaunchResult parseLaunchArguments(const QStringList& args) {
    LaunchOptions opts;
    for (int i = 0; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        if (arg == QLatin1String("-h") || arg == QLatin1String("--help")) {
            opts.showHelp = true;
            continue;
        }
        if (arg == QLatin1String("-v") || arg == QLatin1String("--version")) {
            opts.showVersion = true;
            continue;
        }
        if (arg == QLatin1String("--read-only")) {
            opts.readOnly = true;
            continue;
        }

        auto consumeValue = [&](const QString& flag, std::optional<QString>& target) -> QString {
            if (arg == flag) {
                if (i + 1 >= args.size()) {
                    return QStringLiteral("zinc-mcp: option '%1' requires a value").arg(flag);
                }
                const QString value = args.at(++i);
                if (value.trimmed().isEmpty()) {
                    return QStringLiteral("zinc-mcp: option '%1' requires a non-empty value").arg(flag);
                }
                target = value;
                return {};
            }
            const QString prefix = flag + QLatin1Char('=');
            if (arg.startsWith(prefix)) {
                const QString value = arg.mid(prefix.size());
                if (value.trimmed().isEmpty()) {
                    return QStringLiteral("zinc-mcp: option '%1' requires a non-empty value").arg(prefix);
                }
                target = value;
                return {};
            }
            return QStringLiteral("NOT_MATCHED");
        };

        if (const QString err = consumeValue(QStringLiteral("--zinc"), opts.zincPath); err != QLatin1String("NOT_MATCHED")) {
            if (!err.isEmpty()) return {std::nullopt, err};
            continue;
        }
        if (const QString err = consumeValue(QStringLiteral("--db"), opts.dbPath); err != QLatin1String("NOT_MATCHED")) {
            if (!err.isEmpty()) return {std::nullopt, err};
            continue;
        }
        if (const QString err = consumeValue(QStringLiteral("--workspace"), opts.workspaceToken); err != QLatin1String("NOT_MATCHED")) {
            if (!err.isEmpty()) return {std::nullopt, err};
            continue;
        }

        if (arg.startsWith(QLatin1Char('-'))) {
            return {std::nullopt, QStringLiteral("zinc-mcp: unknown option '%1'").arg(arg)};
        }
        return {std::nullopt, QStringLiteral("zinc-mcp: unexpected positional argument '%1'").arg(arg)};
    }
    return {opts, {}};
}

PathCheck defaultPathCheck(const QString& path) {
    const QFileInfo info(path);
    return PathCheck{info.exists(), info.isDir(), info.isExecutable()};
}

ResolveLaunchResult resolveLaunchConfig(
    const LaunchOptions& opts,
    const QString& bridgeExecutablePath,
    const QString& workingDir,
    bool isMacOs,
    bool isWindows,
    const PathCheckFn& checkPath) {
    ResolvedLaunchConfig out;

    if (opts.zincPath.has_value()) {
        const QString resolved = resolvePath(*opts.zincPath, workingDir);
        const PathCheck chk = checkPath(resolved);
        if (!chk.exists || chk.isDir || !chk.isExecutable) {
            return {std::nullopt,
                    QStringLiteral("zinc-mcp: Zinc executable not found or not executable at '%1' (specified via --zinc)").arg(resolved)};
        }
        out.zincExecutable = resolved;
    } else {
        const QStringList candidates = candidateZincPaths(bridgeExecutablePath, isMacOs, isWindows);
        QString found;
        for (const QString& candidate : candidates) {
            const PathCheck chk = checkPath(candidate);
            if (chk.exists && !chk.isDir && chk.isExecutable) {
                found = candidate;
                break;
            }
        }
        if (found.isEmpty()) {
            return {std::nullopt,
                    QStringLiteral("zinc-mcp: could not locate Zinc executable (checked: %1). Pass --zinc <path>.")
                        .arg(candidates.join(QStringLiteral(", ")))};
        }
        out.zincExecutable = found;
    }

    if (opts.dbPath.has_value()) {
        const QString resolvedDb = resolvePath(*opts.dbPath, workingDir);
        const PathCheck chk = checkPath(resolvedDb);
        if (chk.exists && chk.isDir) {
            return {std::nullopt,
                    QStringLiteral("zinc-mcp: --db path '%1' points to a directory").arg(resolvedDb)};
        }
        out.dbPath = resolvedDb;
    }

    if (opts.workspaceToken.has_value()) {
        const QString& token = *opts.workspaceToken;
        if (token.trimmed().isEmpty()) {
            return {std::nullopt, QStringLiteral("zinc-mcp: --workspace token cannot be empty")};
        }
        if (token.toUtf8().size() > kMaxWorkspaceTokenBytes) {
            return {std::nullopt, QStringLiteral("zinc-mcp: --workspace token exceeds 128 bytes")};
        }
        if (hasControlCharacters(token)) {
            return {std::nullopt, QStringLiteral("zinc-mcp: --workspace token contains invalid control characters")};
        }
        out.workspaceToken = token;
    }

    out.readOnly = opts.readOnly;
    out.backendTimeoutMs = readBoundedEnvInt("ZINC_MCP_BACKEND_TIMEOUT_MS", kDefaultBackendTimeoutMs,
                                             kMinBackendTimeoutMs, kMaxBackendTimeoutMs);
    out.shutdownGraceMs = readBoundedEnvInt("ZINC_MCP_SHUTDOWN_GRACE_MS", kDefaultShutdownGraceMs,
                                            kMinShutdownGraceMs, kMaxShutdownGraceMs);
    return {out, {}};
}

ResolveLaunchResult resolveLaunchConfig(
    const LaunchOptions& opts,
    const QString& bridgeExecutablePath,
    const QString& workingDir) {
#if defined(Q_OS_MACOS)
    constexpr bool kIsMacOs = true;
#else
    constexpr bool kIsMacOs = false;
#endif
#if defined(Q_OS_WIN)
    constexpr bool kIsWindows = true;
#else
    constexpr bool kIsWindows = false;
#endif
    return resolveLaunchConfig(opts, bridgeExecutablePath, workingDir, kIsMacOs, kIsWindows, defaultPathCheck);
}

} // namespace zinc::mcp
